// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_WEBRTC_DTLS_SRTP_TRANSPORT_H_
#define OWT_WEBRTC_DTLS_SRTP_TRANSPORT_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include <boost/asio/steady_timer.hpp>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <srtp2/srtp.h>

#include <IOService.h>
#include <logger.h>

namespace owt_webrtc {

class DtlsCertificate {
public:
    static std::shared_ptr<DtlsCertificate> generate();
    static std::shared_ptr<DtlsCertificate> sharedDefault();

    ~DtlsCertificate();

    X509* x509() const { return m_cert; }
    EVP_PKEY* pkey() const { return m_pkey; }
    const std::string& fingerprintSha256() const { return m_fingerprint; }

private:
    DtlsCertificate(X509* cert, EVP_PKEY* pkey, std::string fingerprint);

    X509* m_cert = nullptr;
    EVP_PKEY* m_pkey = nullptr;
    std::string m_fingerprint;
};

class DtlsSrtpTransport {
    DECLARE_LOGGER();

public:
    enum class Role {
        Server, // setup:passive
        Client, // setup:active
    };

    enum class State {
        New,
        Connecting,
        Connected,
        Failed,
        Closed,
    };

    struct Callbacks {
        std::function<void(const uint8_t* data, size_t len)> sendPacket;
        std::function<void()> onReady;
        std::function<void(const std::string& reason)> onFailed;
        std::function<void(const uint8_t* data, size_t len)> onRtp;
        std::function<void(const uint8_t* data, size_t len)> onRtcp;
    };

    DtlsSrtpTransport(Role role,
                      std::shared_ptr<DtlsCertificate> cert,
                      Callbacks callbacks);
    ~DtlsSrtpTransport();

    DtlsSrtpTransport(const DtlsSrtpTransport&) = delete;
    DtlsSrtpTransport& operator=(const DtlsSrtpTransport&) = delete;

    void setRemoteFingerprint(const std::string& fingerprintSha256);
    void setRole(Role role);
    Role role() const { return m_role; }
    State state() const { return m_state.load(std::memory_order_acquire); }
    bool isReady() const { return state() == State::Connected; }

    bool startHandshake();
    void onIncomingPacket(const uint8_t* data, size_t len);
    bool protectAndSendRtp(const uint8_t* data, size_t len);
    bool protectAndSendRtcp(const uint8_t* data, size_t len);
    void close();

    static bool isDtlsPacket(const uint8_t* data, size_t len);
    static bool isRtpOrRtcpPacket(const uint8_t* data, size_t len);
    static bool isRtcpPacket(const uint8_t* data, size_t len);

private:
    bool initSslLocked();
    void driveHandshakeLocked(std::vector<std::vector<uint8_t>>& outPackets,
                              bool& becameReady,
                              std::string& failReason);
    void flushWbioLocked(std::vector<std::vector<uint8_t>>& outPackets);
    void scheduleTimeoutLocked();
    void cancelTimeoutLocked();
    void onRetransmitTimeout();
    bool verifyPeerFingerprintLocked() const;
    bool exportSrtpKeysLocked(std::string& failReason);
    void cleanupLocked();

    Role m_role;
    std::shared_ptr<DtlsCertificate> m_cert;
    Callbacks m_callbacks;
    std::string m_remoteFingerprint;

    std::atomic<State> m_state{State::New};
    std::atomic<bool> m_alive{true};
    mutable std::mutex m_mutex;

    SSL_CTX* m_sslCtx = nullptr;
    SSL* m_ssl = nullptr;
    BIO* m_rbio = nullptr; // owned by SSL
    BIO* m_wbio = nullptr; // owned by SSL

    srtp_t m_srtpIn = nullptr;
    srtp_t m_srtpOut = nullptr;

    std::shared_ptr<owt_base::IOService> m_ioService;
    std::shared_ptr<boost::asio::steady_timer> m_timer;
};

} // namespace owt_webrtc

#endif // OWT_WEBRTC_DTLS_SRTP_TRANSPORT_H_
