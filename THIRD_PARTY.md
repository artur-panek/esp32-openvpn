# Third-party software and profile data

Original project code is licensed under [MIT](LICENSE). The dependencies and source patches below retain their upstream licenses.

PlatformIO fetches these revisions at build time. The Arduino ZIP includes their headers and upstream notices.

| Dependency | Pinned upstream source | Upstream license |
| --- | --- | --- |
| OpenVPN 3 Core | [OpenVPN/openvpn3 at bfe28287](https://github.com/OpenVPN/openvpn3/tree/bfe28287f6b1a6c2c96a12525184c50e47f02d9f) | [Upstream licensing options](https://github.com/OpenVPN/openvpn3/blob/bfe28287f6b1a6c2c96a12525184c50e47f02d9f/LICENSE.md) |
| Asio | [chriskohlhoff/asio at 03ae834e](https://github.com/chriskohlhoff/asio/tree/03ae834edbace31a96157b89bf50e5ee464e5ef9) | [Boost Software License 1.0](licenses/BSL-1.0.txt) |
| Espressif Asio port headers | [espressif/esp-protocols at aba9f6d1](https://github.com/espressif/esp-protocols/tree/aba9f6d12afa7ef1e7983da8b7aa957205ffa457/components/asio) | [Boost Software License 1.0](licenses/BSL-1.0.txt), except `asio_stub.hpp` ([Apache 2.0](licenses/Apache-2.0.txt)) |
| {fmt} | [fmtlib/fmt at 40626af8](https://github.com/fmtlib/fmt/tree/40626af88bd7df9a5fb80be7b25ac85b122d6c21) | [MIT with the upstream optional exception for embedded object code](https://github.com/fmtlib/fmt/blob/40626af88bd7df9a5fb80be7b25ac85b122d6c21/LICENSE) |

The OpenVPN headers include Linux's `openvpn/dco/ovpn_dco_linux.h` under `(GPL-2.0 WITH Linux-syscall-note) OR BSD-3-Clause`. The [BSD 3-Clause license](licenses/BSD-3-Clause.txt) accompanies the header.

## Source patches

`openvpn3-esp32.patch` modifies OpenVPN's platform identifier, mbedTLS integration and protocol capability reporting. The five upstream headers carry the notice `Copyright (C) 2012- OpenVPN Inc.` and the SPDX expression `MPL-2.0 OR AGPL-3.0-only WITH openvpn3-openssl-exception`. The license texts and upstream exception accompany this source. [MPL 2.0](licenses/MPL-2.0.txt) · [AGPL 3.0](licenses/AGPL-3.0-only.txt) · [OpenVPN linking exception](licenses/openvpn3-openssl-exception.txt)

`asio-esp32.patch` conditionally omits Asio error aliases unused by this ESP32 client. The upstream file `asio/include/asio/error.hpp` carries the notice `Copyright (c) 2003-2024 Christopher M. Kohlhoff (chris at kohlhoff dot com)`. [Boost Software License 1.0](licenses/BSL-1.0.txt)

## eduroam example

The Thomas More example uses public CA certificates and the RADIUS server name supplied by the institution through eduroam CAT. Each institution publishes its own trust settings. [Thomas More profile](https://cat.eduroam.org/user/API.php?action=downloadInstaller&device=eap-generic&profile=3414) · [eduroam Configuration Assistant Tool](https://cat.eduroam.org/)
