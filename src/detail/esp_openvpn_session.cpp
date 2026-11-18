#include "port_config.h"
#include "esp_openvpn_session.h"


#define OPENVPN_LOG(msg) ((void)0)
#define OPENVPN_LOG_NTNL(msg) ((void)0)
#include <openvpn/common/platform.hpp>
#include <openvpn/ssl/sslchoose.hpp>
#include <openvpn/ssl/proto.hpp>
#include <openvpn/crypto/crypto_aead.hpp>
#include <openvpn/frame/frame_init.hpp>
#include <esp_random.h>
#include <lwip/inet.h>
#include <ctime>
#include <cstdio>

namespace esp_openvpn {
using namespace openvpn;

class HardwareEntropy final : public StrongRandomAPI {
public:
    std::string name() const override { return "esp_fill_random"; }
    void rand_bytes(unsigned char* out, size_t size) override { esp_fill_random(out, size); }
    bool rand_bytes_noexcept(unsigned char* out, size_t size) override {
        esp_fill_random(out, size);
        return true;
    }
};

class GcmFactory final : public CryptoDCFactory {
public:
    GcmFactory(const Frame::Ptr& frame, const SessionStats::Ptr& stats) : frame(frame), stats(stats) {}
    CryptoDCContext::Ptr new_obj(CryptoDCSettingsData settings) override {
        if ((settings.cipher() != CryptoAlgs::AES_128_GCM && settings.cipher() != CryptoAlgs::AES_256_GCM) ||
            settings.useEpochKeys())
            throw Exception("Unsupported data cipher");
        return new AEAD::CryptoContext<MbedTLSCryptoAPI>(nullptr, std::move(settings), frame, stats);
    }
private:
    Frame::Ptr frame;
    SessionStats::Ptr stats;
};

struct Session final : ProtoContextCallbackInterface {
    Session(const Config& config, const Callbacks& callbacks) : profile(config), io(callbacks) {}
    Config profile;
    Callbacks io;
    Time clock;
    Frame::Ptr frame;
    SessionStats::Ptr stats;
    std::unique_ptr<ProtoContext> core;
    in_addr local{};
    in_addr remote{};
    const char* failure = nullptr;
    const char* operation = "OpenVPN initialization failed";
    char detail[128]{};
    bool authenticated = false;
    bool pushed = false;
    Time nextPush;

    bool fail(const char* reason) {
        if (!failure) failure = reason;
        return false;
    }
    bool tlsError(const MbedTLSException& exception) {
        // Only emit a locally defined phase or upstream numeric error, never profile or peer text.
        std::snprintf(detail, sizeof(detail), "%s (mbedTLS %d)", operation, exception.get_errnum());
        return fail(detail);
    }

    bool initialize() {
        if (core) return fail("Session already started");
        if (!io.sendUdp || !io.receiveIp || !profile.caPem || !*profile.caPem ||
            !profile.certPem || !*profile.certPem || !profile.keyPem || !*profile.keyPem ||
            !profile.tlsAuthKey || !*profile.tlsAuthKey || !profile.serverName || !*profile.serverName ||
            !profile.localIp || !profile.remoteIp || inet_pton(AF_INET, profile.localIp, &local) != 1 ||
            inet_pton(AF_INET, profile.remoteIp, &remote) != 1 || local.s_addr == remote.s_addr)
            return fail("Invalid OpenVPN credentials, addresses or callbacks");
        if (std::time(nullptr) < 1704067200) return fail("Clock is unsynchronized");
        Time::reset_base_conditional();
        clock.update();
        auto rng = MbedTLSRandom::Ptr(new MbedTLSRandom(StrongRandomAPI::Ptr(new HardwareEntropy)));
        frame = frame_init(false, 1280, 768, false);
        stats.reset(new SessionStats);
        OptionList options;
        options.emplace_back("client");
        options.emplace_back("dev", "tun");
        options.emplace_back("cipher", "AES-128-GCM");
        options.emplace_back("auth", "SHA256");
        options.emplace_back("ca", profile.caPem);
        options.emplace_back("cert", profile.certPem);
        options.emplace_back("key", profile.keyPem);
        options.emplace_back("tls-auth", profile.tlsAuthKey);
        options.emplace_back("remote-cert-tls", "server");
        options.emplace_back("remote-cert-ku", "80");
        options.emplace_back("remote-cert-eku", "1.3.6.1.5.5.7.3.1");
        options.emplace_back("verify-x509-name", profile.serverName, "name");
        options.emplace_back("tls-cert-profile", "preferred");
        options.emplace_back("tls-cipher", "TLS-ECDHE-ECDSA-WITH-AES-128-GCM-SHA256:TLS-ECDHE-RSA-WITH-AES-128-GCM-SHA256:TLS-ECDHE-ECDSA-WITH-AES-256-GCM-SHA384:TLS-ECDHE-RSA-WITH-AES-256-GCM-SHA384");
        options.update_map();
        MbedTLSContext::Config::Ptr tls(new MbedTLSContext::Config);
        tls->set_frame(frame);
        tls->set_rng(rng);
        operation = "OpenVPN certificate or key loading failed";
        tls->load(options, SSLConfigAPI::LF_PARSE_MODE);
        tls->set_tls_version_min(TLSVersion::Type::V1_2);
        ProtoContext::ProtoConfig::Ptr config(new ProtoContext::ProtoConfig);
        config->ssl_factory = tls->new_factory();
        config->frame = frame;
        config->rng = rng;
        config->prng = rng;
        config->now = &clock;
        CryptoAlgs::allow_dc_algs({CryptoAlgs::AES_128_GCM, CryptoAlgs::AES_256_GCM, CryptoAlgs::SHA256});
        config->dc.set_factory(new GcmFactory(frame, stats));
        config->tls_auth_factory.reset(new CryptoOvpnHMACFactory<MbedTLSCryptoAPI>);
        config->tlsprf_factory.reset(new CryptoTLSPRFFactory<MbedTLSCryptoAPI>);
        operation = "OpenVPN profile or control key rejected";
        config->load(options, ProtoContextCompressionOptions(), 1, false);
        config->protocol = Protocol(Protocol::UDPv4);
        config->tun_mtu = 1280;
        config->tun_mtu_max = 1280;
        config->dc_deferred = true;
        core = std::make_unique<ProtoContext>(this, config, stats);
        core->update_now();
        operation = "OpenVPN TLS context creation failed";
        core->reset();
        core->start();
        core->flush(true);
        operation = "OpenVPN TLS handshake or key negotiation failed";
        return !failure;
    }

    void control_net_send(const Buffer& bytes) override {
        if (failure) return;
        if (io.sendUdp(io.context, bytes.c_data(), bytes.size()))
            core->update_last_sent();
        else
            fail("OpenVPN UDP send failed");
    }
    bool supports_epoch_data() override { return false; }
    void active(bool primary) override {
        if (primary) authenticated = true;
    }
    bool validSubnet(const OptionList& opts) const {
        const Option* address = opts.get_ptr("ifconfig");
        if (!address || address->size() != 3 || address->get(1, 16) != profile.localIp)
            return false;
        in_addr mask{};
        if (inet_pton(AF_INET, address->get(2, 16).c_str(), &mask) != 1 || mask.s_addr == 0)
            return false;
        const uint32_t hosts = ~ntohl(mask.s_addr);
        return (hosts & (hosts + 1)) == 0 && ((local.s_addr ^ remote.s_addr) & mask.s_addr) == 0;
    }
    void control_recv(BufferPtr&& bytes) override {
        if (failure) return;
        if (bytes->size() > 2048) { fail("Oversized OpenVPN control message"); return; }
        const auto message = ProtoContext::read_control_string<std::string>(*bytes);
        if (message.starts_with("AUTH_FAILED") || message.starts_with("RESTART") ||
            message.starts_with("HALT") || message == "EXIT") {
            fail("OpenVPN server rejected or closed the session");
            return;
        }
        if (!message.starts_with("PUSH_REPLY,")) return;
        // Duplicate replies can follow a retried PUSH_REQUEST. Preserve session keys and packet IDs.
        if (pushed) return;
        if (!authenticated && !core->data_channel_ready()) { fail("Unauthenticated OpenVPN options"); return; }
        auto opts = OptionList::parse_from_csv_static(message.substr(11), nullptr);
        const auto cipher = opts.get_optional("cipher", 1, 32);
        if ((cipher != "AES-128-GCM" && cipher != "AES-256-GCM") ||
            !validSubnet(opts) ||
            opts.get_optional("topology", 1, 16) != "subnet" ||
            opts.exists("compress") || opts.exists("comp-lzo") || opts.exists("push-continuation") ||
            opts.exists("redirect-gateway") || opts.exists("redirect-private") ||
            opts.exists("auth-token") || (opts.exists("auth") && opts.get("auth", 1, 16) != "SHA256") ||
            !opts.exists("peer-id") || opts.get("peer-id").get_num<int>(1) < 0) {
            fail("Rejected OpenVPN tunnel addresses, cipher or pushed options");
            return;
        }
        // The network adapter installs only the configured /32. Routes and DNS are never imported.
        if (opts.exists("route-gateway") && opts.get("route-gateway", 1, 32) != profile.remoteIp) {
            fail("Unexpected OpenVPN tunnel gateway");
            return;
        }
        // Only these fields take part in data-channel negotiation. Routes, DNS, timers and
        // optional control-channel protocols cannot change this client's local policy.
        OptionList negotiated;
        for (const char* field : {"cipher", "auth", "peer-id", "key-derivation", "protocol-flags"}) {
            if (const Option* opt = opts.get_ptr(field)) negotiated.push_back(*opt);
        }
        negotiated.update_map();
        if (const Option* flags = negotiated.get_ptr("protocol-flags")) {
            for (size_t i = 1; i < flags->size(); ++i) {
                const auto flag = flags->get(i, 32);
                if (flag != "tls-ekm" && flag != "cc-exit") {
                    fail("Server requested an unsupported OpenVPN protocol flag");
                    return;
                }
            }
        }
        core->process_push(negotiated, ProtoContextCompressionOptions());
        if (core->conf().dc.key_derivation() != CryptoAlgs::KeyDerivation::TLS_EKM) {
            fail("Server did not negotiate TLS exporter data keys");
            return;
        }
        core->init_data_channel();
        pushed = core->data_channel_ready();
        if (!pushed) fail("OpenVPN data channel initialization failed");
    }
    bool validateIp(const uint8_t* bytes, size_t count, const in_addr& src, const in_addr& dest) {
        return bytes && count >= 20 && count <= 1280 && bytes[0] >> 4 == 4 &&
               (bytes[0] & 15) >= 5 && (bytes[0] & 15) * 4U <= count &&
               ((size_t(bytes[2]) << 8) | bytes[3]) == count &&
               std::memcmp(bytes + 12, &src.s_addr, 4) == 0 &&
               std::memcmp(bytes + 16, &dest.s_addr, 4) == 0;
    }
};

Session* create(const Config& profile, const Callbacks& callbacks) {
    return new (std::nothrow) Session(profile, callbacks);
}
void destroy(Session* session) { delete session; }
const char* error(const Session* s) { return s ? s->failure : "Unable to allocate OpenVPN session"; }
bool ready(const Session* s) {
    return s && !s->failure && s->pushed && !s->core->invalidated() && s->core->data_channel_ready();
}
bool start(Session* s) {
    if (!s || s->failure) return false;
    try { return s->initialize(); }
    catch (const std::bad_alloc&) { return s->fail("Insufficient heap for OpenVPN initialization"); }
    catch (const MbedTLSException& e) { return s->tlsError(e); }
    catch (...) { return s->fail(s->operation); }
}
bool tick(Session* s) {
    if (!s || !s->core || s->failure) return false;
    try {
        s->core->update_now();
        if (s->core->now() >= s->core->next_housekeeping()) s->core->housekeeping();
        if (s->core->invalidated()) return s->fail(Error::name(s->core->invalidation_reason()));
        if (s->authenticated && !s->pushed && s->core->now() >= s->nextPush) {
            s->core->write_control_string(std::string("PUSH_REQUEST"));
            s->nextPush = s->core->now() + Time::Duration::seconds(4);
        }
        s->core->flush(true);
        return !s->failure;
    } catch (const std::bad_alloc&) { return s->fail("Insufficient heap for OpenVPN state"); }
    catch (const MbedTLSException& e) { return s->tlsError(e); }
    catch (...) { return s->fail("OpenVPN handshake or key negotiation failed"); }
}
bool receive(Session* s, const uint8_t* bytes, size_t count) {
    if (!s || !s->core || s->failure) return false;
    if (!bytes || count == 0 || count > 2048) return true;
    try {
        s->core->update_now();
        BufferAllocated buf;
        s->frame->prepare(Frame::READ_LINK_UDP, buf);
        buf.write(bytes, count);
        const auto type = s->core->packet_type(buf);
        if (type.is_control()) {
            s->core->control_net_recv(type, std::move(buf));
            s->core->flush(true);
        } else if (type.is_data() && ready(s)) {
            s->core->data_decrypt(type, buf);
            if (s->validateIp(buf.c_data(), buf.size(), s->remote, s->local))
                s->io.receiveIp(s->io.context, buf.c_data(), buf.size());
            s->core->flush(false);
        }
        return !s->failure;
    } catch (const std::bad_alloc&) { return s->fail("Insufficient heap during OpenVPN handshake"); }
    catch (const MbedTLSException& e) { return s->tlsError(e); }
    catch (...) { return s->fail("OpenVPN TLS verification or protocol processing failed"); }
}
bool sendIp(Session* s, const uint8_t* bytes, size_t count) {
    if (!ready(s) || !s->validateIp(bytes, count, s->local, s->remote)) return false;
    try {
        s->core->update_now();
        BufferAllocated buf;
        s->frame->prepare(Frame::READ_TUN, buf);
        buf.write(bytes, count);
        s->core->data_encrypt(buf);
        if (buf.empty()) return false;
        if (!s->io.sendUdp(s->io.context, buf.c_data(), buf.size()))
            return s->fail("OpenVPN UDP send failed");
        s->core->update_last_sent();
        return true;
    } catch (...) { return s->fail("OpenVPN data encryption failed"); }
}
} // namespace esp_openvpn
