#pragma once

// These options affect the OpenVPN translation unit, not the application.
#define USE_MBEDTLS
#define USE_ASIO
#define ASIO_STANDALONE
#define FMT_HEADER_ONLY
#define OPENVPN_DISABLE_MBEDTLS_PLATFORM_ENTROPY_POLL
#define ASIO_DISABLE_SERIAL_PORT
#define ASIO_SEPARATE_COMPILATION
#define ASIO_HAS_PTHREADS
#define ASIO_NO_TYPEID
#define OPENSSL_NO_ENGINE
#define ASIO_DETAIL_IMPL_POSIX_EVENT_IPP
#define OPENVPN_ESP32_OMIT_ASIO_ERROR_ALIASES
#ifndef SA_RESTART
#define SA_RESTART 0x01
#endif
#ifndef SA_NOCLDSTOP
#define SA_NOCLDSTOP 0x2
#endif
#ifndef SA_NOCLDWAIT
#define SA_NOCLDWAIT 0x4
#endif
