// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_WEBRTC_DTLS_SRTP_TRANSPORT_H_
#define FRAMEDAG_WEBRTC_DTLS_SRTP_TRANSPORT_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>

#include <asio/steady_timer.hpp>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <srtp2/srtp.h>

#include <IOService.h>
#include <logger.h>

namespace framedag_webrtc {

class DtlsCertificate {
public:
    static std::shared_ptr<DtlsCertificate> generate();
    static std::shared_ptr<DtlsCertificate> sharedDefault();

    ~DtlsCertificate();

    struct PrivateCtorTag {
    private:
        PrivateCtorTag() = default;
        friend class DtlsCertificate;
    };

    DtlsCertificate(PrivateCtorTag, X509* cert, EVP_PKEY* pkey, std::string fingerprint);

    [[nodiscard]] X509* x509() const noexcept { return m_cert; }
    [[nodiscard]] EVP_PKEY* pkey() const noexcept { return m_pkey; }
    [[nodiscard]] const std::string& fingerprintSha256() const noexcept { return m_fingerprint; }

private:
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
        std::function<void(std::span<const uint8_t> data)> sendPacket;
        std::function<void()> onReady;
        std::function<void(const std::string& reason)> onFailed;
        std::function<void(std::span<const uint8_t> data)> onRtp;
        std::function<void(std::span<const uint8_t> data)> onRtcp;
    };

    DtlsSrtpTransport(Role role,
                      std::shared_ptr<DtlsCertificate> cert,
                      Callbacks callbacks);
    ~DtlsSrtpTransport();

    DtlsSrtpTransport(const DtlsSrtpTransport&) = delete;
    DtlsSrtpTransport& operator=(const DtlsSrtpTransport&) = delete;
    DtlsSrtpTransport(DtlsSrtpTransport&&) = delete;
    DtlsSrtpTransport& operator=(DtlsSrtpTransport&&) = delete;

    void setRemoteFingerprint(std::string_view fingerprintSha256);
    void setRole(Role role);
    [[nodiscard]] Role role() const noexcept { return m_role; }
    [[nodiscard]] State state() const noexcept { return m_state.load(std::memory_order_acquire); }
    [[nodiscard]] bool isReady() const noexcept { return state() == State::Connected; }

    bool startHandshake();
    void onIncomingPacket(std::span<const uint8_t> data);
    bool protectAndSendRtp(std::span<const uint8_t> data);
    bool protectAndSendRtcp(std::span<const uint8_t> data);
    void close();

    static bool isDtlsPacket(std::span<const uint8_t> data);
    static bool isRtpOrRtcpPacket(std::span<const uint8_t> data);
    static bool isRtcpPacket(std::span<const uint8_t> data);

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

    std::shared_ptr<framedag_base::IOService> m_ioService;
    std::shared_ptr<asio::steady_timer> m_timer;
};

} // namespace framedag_webrtc

#endif // FRAMEDAG_WEBRTC_DTLS_SRTP_TRANSPORT_H_
