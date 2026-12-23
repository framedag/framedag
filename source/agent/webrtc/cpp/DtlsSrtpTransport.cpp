// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include "DtlsSrtpTransport.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string_view>
#include <vector>

#include <boost/asio/post.hpp>
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/sha.h>

namespace owt_webrtc {

DEFINE_LOGGER(DtlsSrtpTransport, "owt.DtlsSrtpTransport");

namespace {

std::once_flag g_srtpInitOnce;

struct X509Deleter {
    void operator()(X509* cert) const noexcept
    {
        if (cert) {
            X509_free(cert);
        }
    }
};
using X509Ptr = std::unique_ptr<X509, X509Deleter>;

struct PkeyDeleter {
    void operator()(EVP_PKEY* pkey) const noexcept
    {
        if (pkey) {
            EVP_PKEY_free(pkey);
        }
    }
};
using PkeyPtr = std::unique_ptr<EVP_PKEY, PkeyDeleter>;

void ensureSrtpInit()
{
    std::call_once(g_srtpInitOnce, []() {
        srtp_init();
    });
}

std::string normalizeFingerprint(std::string_view fp)
{
    std::string out;
    out.reserve(fp.size());
    for (unsigned char c : fp) {
        if (std::isxdigit(c)) {
            out.push_back(static_cast<char>(std::toupper(c)));
        }
    }
    return out;
}

std::string computeCertSha256(const X509* cert)
{
    if (!cert) {
        return {};
    }
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digestLen = 0;
    if (X509_digest(cert, EVP_sha256(), digest.data(), &digestLen) != 1 || digestLen == 0) {
        return {};
    }
    constexpr char kHexDigits[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(static_cast<size_t>(digestLen) * 3 - 1);
    for (unsigned int i = 0; i < digestLen; ++i) {
        if (i > 0) {
            out.push_back(':');
        }
        out.push_back(kHexDigits[digest[i] >> 4]);
        out.push_back(kHexDigits[digest[i] & 0x0F]);
    }
    return out;
}

int verifyAlwaysOk(int /*preverifyOk*/, X509_STORE_CTX* /*ctx*/)
{
    // WebRTC authenticates self-signed peer certs via SDP SHA-256 fingerprint.
    return 1;
}

std::string lastOpenSslError()
{
    unsigned long err = ERR_get_error();
    if (err == 0) {
        return "unknown OpenSSL error";
    }
    std::array<char, 256> buf{};
    ERR_error_string_n(err, buf.data(), buf.size());
    return std::string(buf.data());
}

} // namespace

DtlsCertificate::DtlsCertificate(PrivateCtorTag, X509* cert, EVP_PKEY* pkey, std::string fingerprint)
    : m_cert(cert)
    , m_pkey(pkey)
    , m_fingerprint(std::move(fingerprint))
{
}

DtlsCertificate::~DtlsCertificate()
{
    if (m_cert) {
        X509_free(m_cert);
    }
    if (m_pkey) {
        EVP_PKEY_free(m_pkey);
    }
}

std::shared_ptr<DtlsCertificate> DtlsCertificate::generate()
{
    PkeyPtr pkey(EVP_EC_gen("P-256"));
    if (!pkey) {
        return nullptr;
    }

    X509Ptr x509(X509_new());
    if (!x509) {
        return nullptr;
    }

    X509_set_version(x509.get(), 2);
    ASN1_INTEGER_set(X509_get_serialNumber(x509.get()), 1);
    X509_gmtime_adj(X509_get_notBefore(x509.get()), -60);
    X509_gmtime_adj(X509_get_notAfter(x509.get()), 60L * 60L * 24L * 365L);

    X509_set_pubkey(x509.get(), pkey.get());
    X509_NAME* name = X509_get_subject_name(x509.get());
    X509_NAME_add_entry_by_txt(
        name, "CN", MBSTRING_ASC,
        reinterpret_cast<const unsigned char*>("owt-webrtc-cpp20"), -1, -1, 0);
    X509_set_issuer_name(x509.get(), name);

    if (X509_sign(x509.get(), pkey.get(), EVP_sha256()) == 0) {
        return nullptr;
    }

    std::string fp = computeCertSha256(x509.get());
    return std::make_shared<DtlsCertificate>(
        PrivateCtorTag{}, x509.release(), pkey.release(), std::move(fp));
}

std::shared_ptr<DtlsCertificate> DtlsCertificate::sharedDefault()
{
    static std::shared_ptr<DtlsCertificate> instance = generate();
    return instance;
}

DtlsSrtpTransport::DtlsSrtpTransport(Role role,
                                     std::shared_ptr<DtlsCertificate> cert,
                                     Callbacks callbacks)
    : m_role(role)
    , m_cert(cert ? std::move(cert) : DtlsCertificate::sharedDefault())
    , m_callbacks(std::move(callbacks))
    , m_ioService(owt_base::getIOService())
{
    ensureSrtpInit();
}

DtlsSrtpTransport::~DtlsSrtpTransport()
{
    close();
}

void DtlsSrtpTransport::setRemoteFingerprint(std::string_view fingerprintSha256)
{
    std::scoped_lock lock(m_mutex);
    m_remoteFingerprint.assign(fingerprintSha256);
}

void DtlsSrtpTransport::setRole(Role role)
{
    std::scoped_lock lock(m_mutex);
    if (m_state.load(std::memory_order_acquire) == State::New) {
        m_role = role;
    }
}

bool DtlsSrtpTransport::isDtlsPacket(std::span<const uint8_t> data)
{
    return !data.empty() && data[0] >= 20 && data[0] <= 63;
}

bool DtlsSrtpTransport::isRtpOrRtcpPacket(std::span<const uint8_t> data)
{
    return data.size() >= 12 && data[0] >= 128 && data[0] <= 191;
}

bool DtlsSrtpTransport::isRtcpPacket(std::span<const uint8_t> data)
{
    if (!isRtpOrRtcpPacket(data)) {
        return false;
    }
    const uint8_t pt = data[1];
    return pt >= 192 && pt <= 223;
}

bool DtlsSrtpTransport::initSslLocked()
{
    if (m_ssl) {
        return true;
    }
    if (!m_cert || !m_cert->x509() || !m_cert->pkey()) {
        ELOG_ERROR("Missing DTLS certificate");
        return false;
    }

    m_sslCtx = SSL_CTX_new(DTLS_method());
    if (!m_sslCtx) {
        ELOG_ERROR("SSL_CTX_new failed: %s", lastOpenSslError().c_str());
        return false;
    }

    SSL_CTX_set_min_proto_version(m_sslCtx, DTLS1_2_VERSION);
    SSL_CTX_set_max_proto_version(m_sslCtx, DTLS1_2_VERSION);

    if (SSL_CTX_use_certificate(m_sslCtx, m_cert->x509()) != 1 ||
        SSL_CTX_use_PrivateKey(m_sslCtx, m_cert->pkey()) != 1 ||
        SSL_CTX_check_private_key(m_sslCtx) != 1) {
        ELOG_ERROR("Failed to load DTLS cert/key: %s", lastOpenSslError().c_str());
        cleanupLocked();
        return false;
    }

    if (SSL_CTX_set_tlsext_use_srtp(
            m_sslCtx, "SRTP_AEAD_AES_128_GCM:SRTP_AES128_CM_SHA1_80") != 0) {
        ELOG_ERROR("SSL_CTX_set_tlsext_use_srtp failed: %s", lastOpenSslError().c_str());
        cleanupLocked();
        return false;
    }

    SSL_CTX_set_verify(m_sslCtx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, verifyAlwaysOk);
    SSL_CTX_set_verify_depth(m_sslCtx, 4);

    m_ssl = SSL_new(m_sslCtx);
    if (!m_ssl) {
        ELOG_ERROR("SSL_new failed: %s", lastOpenSslError().c_str());
        cleanupLocked();
        return false;
    }

    m_rbio = BIO_new(BIO_s_mem());
    m_wbio = BIO_new(BIO_s_mem());
    BIO_set_mem_eof_return(m_rbio, -1);
    BIO_set_mem_eof_return(m_wbio, -1);
    SSL_set_bio(m_ssl, m_rbio, m_wbio);

    if (m_role == Role::Server) {
        SSL_set_accept_state(m_ssl);
    } else {
        SSL_set_connect_state(m_ssl);
    }

    SSL_set_options(m_ssl, SSL_OP_NO_QUERY_MTU);
    DTLS_set_link_mtu(m_ssl, 1200);
    SSL_set_mtu(m_ssl, 1200);
    return true;
}

bool DtlsSrtpTransport::startHandshake()
{
    std::vector<std::vector<uint8_t>> outPackets;
    bool becameReady = false;
    std::string failReason;
    {
        std::scoped_lock lock(m_mutex);
        if (!m_alive.load(std::memory_order_acquire) ||
            m_state.load(std::memory_order_acquire) == State::Closed) {
            return false;
        }
        if (!initSslLocked()) {
            m_state.store(State::Failed, std::memory_order_release);
            failReason = "DTLS SSL init failed";
        } else {
            if (m_state.load(std::memory_order_acquire) == State::New) {
                m_state.store(State::Connecting, std::memory_order_release);
            }
            driveHandshakeLocked(outPackets, becameReady, failReason);
        }
    }

    for (const auto& pkt : outPackets) {
        if (m_callbacks.sendPacket) {
            m_callbacks.sendPacket(pkt);
        }
    }
    if (!failReason.empty() && m_callbacks.onFailed) {
        m_callbacks.onFailed(failReason);
        return false;
    }
    if (becameReady && m_callbacks.onReady) {
        m_callbacks.onReady();
    }
    return true;
}

void DtlsSrtpTransport::flushWbioLocked(std::vector<std::vector<uint8_t>>& outPackets)
{
    if (!m_wbio) {
        return;
    }
    while (true) {
        const int pending = BIO_ctrl_pending(m_wbio);
        if (pending <= 0) {
            break;
        }
        std::vector<uint8_t> pkt(static_cast<size_t>(pending));
        const int n = BIO_read(m_wbio, pkt.data(), pending);
        if (n <= 0) {
            break;
        }
        pkt.resize(static_cast<size_t>(n));
        outPackets.push_back(std::move(pkt));
    }
}

void DtlsSrtpTransport::driveHandshakeLocked(std::vector<std::vector<uint8_t>>& outPackets,
                                             bool& becameReady,
                                             std::string& failReason)
{
    if (!m_ssl) {
        return;
    }

    if (!SSL_is_init_finished(m_ssl)) {
        const int ret = SSL_do_handshake(m_ssl);
        flushWbioLocked(outPackets);
        if (ret == 1 || SSL_is_init_finished(m_ssl)) {
            cancelTimeoutLocked();
            if (!verifyPeerFingerprintLocked()) {
                m_state.store(State::Failed, std::memory_order_release);
                failReason = "DTLS peer fingerprint mismatch";
                return;
            }
            if (!exportSrtpKeysLocked(failReason)) {
                m_state.store(State::Failed, std::memory_order_release);
                return;
            }
            m_state.store(State::Connected, std::memory_order_release);
            becameReady = true;
            ELOG_INFO("DTLS-SRTP handshake completed (role=%s)",
                      m_role == Role::Server ? "server" : "client");
            return;
        }

        const int sslErr = SSL_get_error(m_ssl, ret);
        if (sslErr == SSL_ERROR_WANT_READ || sslErr == SSL_ERROR_WANT_WRITE) {
            scheduleTimeoutLocked();
        } else {
            cancelTimeoutLocked();
            failReason = "DTLS handshake failed: " + lastOpenSslError();
            ELOG_ERROR("%s", failReason.c_str());
            m_state.store(State::Failed, std::memory_order_release);
        }
    }
}

bool DtlsSrtpTransport::verifyPeerFingerprintLocked() const
{
    if (m_remoteFingerprint.empty()) {
        return true;
    }
    X509* peerCert = SSL_get_peer_certificate(m_ssl);
    if (!peerCert) {
        ELOG_ERROR("Peer did not present DTLS certificate");
        return false;
    }
    const std::string actual = computeCertSha256(peerCert);
    X509_free(peerCert);

    const bool match = (normalizeFingerprint(actual) == normalizeFingerprint(m_remoteFingerprint));
    if (!match) {
        ELOG_ERROR("DTLS fingerprint mismatch: expected=%s actual=%s",
                   m_remoteFingerprint.c_str(), actual.c_str());
    }
    return match;
}

bool DtlsSrtpTransport::exportSrtpKeysLocked(std::string& failReason)
{
    SRTP_PROTECTION_PROFILE* profile = SSL_get_selected_srtp_profile(m_ssl);
    if (!profile) {
        failReason = "No SRTP protection profile negotiated";
        return false;
    }

    size_t keyLen = 0;
    size_t saltLen = 0;
    bool useGcm = false;
    if (profile->id == SRTP_AEAD_AES_128_GCM) {
        keyLen = 16;
        saltLen = 12;
        useGcm = true;
    } else if (profile->id == SRTP_AES128_CM_SHA1_80) {
        keyLen = 16;
        saltLen = 14;
        useGcm = false;
    } else {
        failReason = std::string("Unsupported SRTP profile: ") + (profile->name ? profile->name : "unknown");
        return false;
    }

    const size_t totalLen = 2 * (keyLen + saltLen);
    std::vector<uint8_t> material(totalLen, 0);
    constexpr const char kLabel[] = "EXTRACTOR-dtls_srtp";
    if (SSL_export_keying_material(m_ssl,
                                   material.data(),
                                   material.size(),
                                   kLabel,
                                   sizeof(kLabel) - 1,
                                   nullptr,
                                   0,
                                   0) != 1) {
        failReason = "SSL_export_keying_material failed";
        return false;
    }

    const uint8_t* clientKey = material.data();
    const uint8_t* serverKey = clientKey + keyLen;
    const uint8_t* clientSalt = serverKey + keyLen;
    const uint8_t* serverSalt = clientSalt + saltLen;

    std::vector<uint8_t> inKeySalt(keyLen + saltLen);
    std::vector<uint8_t> outKeySalt(keyLen + saltLen);
    if (m_role == Role::Server) {
        std::memcpy(inKeySalt.data(), clientKey, keyLen);
        std::memcpy(inKeySalt.data() + keyLen, clientSalt, saltLen);
        std::memcpy(outKeySalt.data(), serverKey, keyLen);
        std::memcpy(outKeySalt.data() + keyLen, serverSalt, saltLen);
    } else {
        std::memcpy(inKeySalt.data(), serverKey, keyLen);
        std::memcpy(inKeySalt.data() + keyLen, serverSalt, saltLen);
        std::memcpy(outKeySalt.data(), clientKey, keyLen);
        std::memcpy(outKeySalt.data() + keyLen, clientSalt, saltLen);
    }

    auto makePolicy = [&](srtp_policy_t& policy, srtp_ssrc_type_t ssrcType, uint8_t* key) {
        std::memset(&policy, 0, sizeof(policy));
        if (useGcm) {
            srtp_crypto_policy_set_aes_gcm_128_16_auth(&policy.rtp);
            srtp_crypto_policy_set_aes_gcm_128_16_auth(&policy.rtcp);
        } else {
            srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&policy.rtp);
            srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&policy.rtcp);
        }
        policy.ssrc.type = ssrcType;
        policy.key = key;
        policy.next = nullptr;
    };

    srtp_policy_t inPolicy{};
    srtp_policy_t outPolicy{};
    makePolicy(inPolicy, ssrc_any_inbound, inKeySalt.data());
    makePolicy(outPolicy, ssrc_any_outbound, outKeySalt.data());

    srtp_err_status_t status = srtp_create(&m_srtpIn, &inPolicy);
    if (status != srtp_err_status_ok) {
        failReason = "srtp_create(in) failed: " + std::to_string(static_cast<int>(status));
        return false;
    }
    status = srtp_create(&m_srtpOut, &outPolicy);
    if (status != srtp_err_status_ok) {
        srtp_dealloc(m_srtpIn);
        m_srtpIn = nullptr;
        failReason = "srtp_create(out) failed: " + std::to_string(static_cast<int>(status));
        return false;
    }
    return true;
}

void DtlsSrtpTransport::scheduleTimeoutLocked()
{
    if (!m_ssl || !m_alive.load(std::memory_order_acquire)) {
        return;
    }
    struct timeval tv{};
    if (DTLSv1_get_timeout(m_ssl, &tv) != 1) {
        return;
    }
    const auto delayMs = std::max<int64_t>(
        10, static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000);
    if (!m_timer) {
        m_timer = std::make_shared<boost::asio::steady_timer>(m_ioService->service());
    }
    m_timer->expires_after(std::chrono::milliseconds{delayMs});
    auto timer = m_timer;
    timer->async_wait([this](const boost::system::error_code& waitEc) {
        if (!waitEc && m_alive.load(std::memory_order_acquire)) {
            onRetransmitTimeout();
        }
    });
}

void DtlsSrtpTransport::cancelTimeoutLocked()
{
    if (m_timer) {
        boost::system::error_code ec;
        m_timer->cancel(ec);
    }
}

void DtlsSrtpTransport::onRetransmitTimeout()
{
    std::vector<std::vector<uint8_t>> outPackets;
    {
        std::scoped_lock lock(m_mutex);
        if (!m_alive.load(std::memory_order_acquire) || !m_ssl || SSL_is_init_finished(m_ssl)) {
            return;
        }
        if (DTLSv1_handle_timeout(m_ssl) > 0) {
            flushWbioLocked(outPackets);
        }
        scheduleTimeoutLocked();
    }
    for (const auto& pkt : outPackets) {
        if (m_callbacks.sendPacket) {
            m_callbacks.sendPacket(pkt);
        }
    }
}

void DtlsSrtpTransport::onIncomingPacket(std::span<const uint8_t> data)
{
    if (data.empty() || !m_alive.load(std::memory_order_acquire)) {
        return;
    }

    if (isDtlsPacket(data)) {
        std::vector<std::vector<uint8_t>> outPackets;
        bool becameReady = false;
        std::string failReason;
        {
            std::scoped_lock lock(m_mutex);
            if (!m_alive.load(std::memory_order_acquire) ||
                m_state.load(std::memory_order_acquire) == State::Closed) {
                return;
            }
            if (!initSslLocked()) {
                m_state.store(State::Failed, std::memory_order_release);
                failReason = "DTLS SSL init failed";
            } else {
                if (m_state.load(std::memory_order_acquire) == State::New) {
                    m_state.store(State::Connecting, std::memory_order_release);
                }
                BIO_write(m_rbio, data.data(), static_cast<int>(data.size()));
                driveHandshakeLocked(outPackets, becameReady, failReason);
            }
        }
        for (const auto& pkt : outPackets) {
            if (m_callbacks.sendPacket) {
                m_callbacks.sendPacket(pkt);
            }
        }
        if (!failReason.empty() && m_callbacks.onFailed) {
            m_callbacks.onFailed(failReason);
            return;
        }
        if (becameReady && m_callbacks.onReady) {
            m_callbacks.onReady();
        }
        return;
    }

    if (isRtpOrRtcpPacket(data)) {
        const bool rtcp = isRtcpPacket(data);
        std::vector<uint8_t> buf(data.begin(), data.end());
        int outLen = static_cast<int>(buf.size());
        srtp_err_status_t status = srtp_err_status_fail;
        {
            std::scoped_lock lock(m_mutex);
            if (!m_srtpIn || !m_alive.load(std::memory_order_acquire)) {
                return;
            }
            status = rtcp
                ? srtp_unprotect_rtcp(m_srtpIn, buf.data(), &outLen)
                : srtp_unprotect(m_srtpIn, buf.data(), &outLen);
        }
        if (status != srtp_err_status_ok || outLen <= 0) {
            return;
        }
        const auto plain = std::span<const uint8_t>(buf.data(), static_cast<size_t>(outLen));
        if (rtcp) {
            if (m_callbacks.onRtcp) {
                m_callbacks.onRtcp(plain);
            }
        } else {
            if (m_callbacks.onRtp) {
                m_callbacks.onRtp(plain);
            }
        }
    }
}

bool DtlsSrtpTransport::protectAndSendRtp(std::span<const uint8_t> data)
{
    if (data.empty() || !isReady()) {
        return false;
    }
    std::vector<uint8_t> buf(data.size() + SRTP_MAX_TRAILER_LEN + 64);
    std::memcpy(buf.data(), data.data(), data.size());
    int outLen = static_cast<int>(data.size());
    {
        std::scoped_lock lock(m_mutex);
        if (!m_srtpOut || !m_alive.load(std::memory_order_acquire)) {
            return false;
        }
        if (srtp_protect(m_srtpOut, buf.data(), &outLen) != srtp_err_status_ok || outLen <= 0) {
            return false;
        }
    }
    if (m_callbacks.sendPacket) {
        m_callbacks.sendPacket(std::span<const uint8_t>(buf.data(), static_cast<size_t>(outLen)));
        return true;
    }
    return false;
}

bool DtlsSrtpTransport::protectAndSendRtcp(std::span<const uint8_t> data)
{
    if (data.empty() || !isReady()) {
        return false;
    }
    std::vector<uint8_t> buf(data.size() + SRTP_MAX_TRAILER_LEN + 64);
    std::memcpy(buf.data(), data.data(), data.size());
    int outLen = static_cast<int>(data.size());
    {
        std::scoped_lock lock(m_mutex);
        if (!m_srtpOut || !m_alive.load(std::memory_order_acquire)) {
            return false;
        }
        if (srtp_protect_rtcp(m_srtpOut, buf.data(), &outLen) != srtp_err_status_ok || outLen <= 0) {
            return false;
        }
    }
    if (m_callbacks.sendPacket) {
        m_callbacks.sendPacket(std::span<const uint8_t>(buf.data(), static_cast<size_t>(outLen)));
        return true;
    }
    return false;
}

void DtlsSrtpTransport::cleanupLocked()
{
    cancelTimeoutLocked();
    m_timer.reset();
    if (m_srtpIn) {
        srtp_dealloc(m_srtpIn);
        m_srtpIn = nullptr;
    }
    if (m_srtpOut) {
        srtp_dealloc(m_srtpOut);
        m_srtpOut = nullptr;
    }
    if (m_ssl) {
        SSL_free(m_ssl); // also frees m_rbio / m_wbio
        m_ssl = nullptr;
        m_rbio = nullptr;
        m_wbio = nullptr;
    }
    if (m_sslCtx) {
        SSL_CTX_free(m_sslCtx);
        m_sslCtx = nullptr;
    }
}

void DtlsSrtpTransport::close()
{
    m_alive.store(false, std::memory_order_release);
    std::scoped_lock lock(m_mutex);
    m_state.store(State::Closed, std::memory_order_release);
    cleanupLocked();
}

} // namespace owt_webrtc
