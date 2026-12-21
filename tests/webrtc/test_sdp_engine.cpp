#include <gtest/gtest.h>

#include "SdpEngine.h"

using namespace owt_webrtc;

namespace {

const char* kSampleChromeOffer =
    "v=0\r\n"
    "o=- 4611731400430051336 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "a=group:BUNDLE 0 1\r\n"
    "m=audio 9 UDP/TLS/RTP/SAVPF 111 0\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=ice-ufrag:abcd\r\n"
    "a=ice-pwd:abcdefghijklmnopqrstuvwx\r\n"
    "a=fingerprint:sha-256 11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00\r\n"
    "a=setup:actpass\r\n"
    "a=mid:0\r\n"
    "a=extmap:1 urn:ietf:params:rtp-hdrext:sdes:mid\r\n"
    "a=sendonly\r\n"
    "a=rtcp-mux\r\n"
    "a=rtpmap:111 opus/48000/2\r\n"
    "a=fmtp:111 minptime=10;useinbandfec=1\r\n"
    "a=rtpmap:0 PCMU/8000\r\n"
    "a=ssrc:123456 cname:alice\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 96 102\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=ice-ufrag:abcd\r\n"
    "a=ice-pwd:abcdefghijklmnopqrstuvwx\r\n"
    "a=fingerprint:sha-256 11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00\r\n"
    "a=setup:actpass\r\n"
    "a=mid:1\r\n"
    "a=extmap:1 urn:ietf:params:rtp-hdrext:sdes:mid\r\n"
    "a=extmap:3 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
    "a=sendrecv\r\n"
    "a=rtcp-mux\r\n"
    "a=rtpmap:96 VP8/90000\r\n"
    "a=rtcp-fb:96 nack pli\r\n"
    "a=rtpmap:102 H264/90000\r\n"
    "a=ssrc:654321 cname:alice\r\n";

} // namespace

TEST(SdpEngineTest, ParseAndNegotiateAnswer) {
    auto offer = SdpEngine::parse(kSampleChromeOffer);
    ASSERT_TRUE(offer.has_value());
    EXPECT_EQ(offer->bundleMids.size(), 2u);
    ASSERT_EQ(offer->media.size(), 2u);
    EXPECT_EQ(offer->iceUfrag, "abcd");
    EXPECT_EQ(offer->setup, "actpass");
    EXPECT_EQ(offer->media[0].kind, MediaKind::Audio);
    EXPECT_EQ(offer->media[0].ssrcs[0].ssrc, 123456u);
    EXPECT_EQ(offer->media[1].kind, MediaKind::Video);
    EXPECT_EQ(offer->media[1].ssrcs[0].ssrc, 654321u);

    LocalSdpParams local;
    local.iceUfrag = "srvufrag";
    local.icePwd = "srvpassword123456789012345";
    local.fingerprint = "AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99";
    local.videoSsrcsToAssign = {999001};

    auto negotiated = SdpEngine::negotiateAnswer(*offer, local);
    EXPECT_EQ(negotiated.answer.setup, "passive");
    ASSERT_EQ(negotiated.tracks.size(), 2u);
    EXPECT_EQ(negotiated.tracks[0].localDirection, MediaDirection::RecvOnly);
    EXPECT_EQ(negotiated.tracks[0].codecName, "OPUS");
    EXPECT_EQ(negotiated.tracks[0].remoteSsrc, 123456u);

    EXPECT_EQ(negotiated.tracks[1].localDirection, MediaDirection::SendRecv);
    EXPECT_EQ(negotiated.tracks[1].codecName, "VP8");
    EXPECT_EQ(negotiated.tracks[1].negotiatedPayloadType, 96);
    EXPECT_EQ(negotiated.tracks[1].remoteSsrc, 654321u);
    EXPECT_EQ(negotiated.tracks[1].localSsrc, 999001u);
    EXPECT_EQ(negotiated.tracks[1].transportCcExtId, 3);

    auto reparsed = SdpEngine::parse(negotiated.answerSdp);
    ASSERT_TRUE(reparsed.has_value());
    EXPECT_EQ(reparsed->media.size(), 2u);
    EXPECT_EQ(reparsed->media[0].direction, MediaDirection::RecvOnly);
    EXPECT_EQ(reparsed->media[1].direction, MediaDirection::SendRecv);
    EXPECT_EQ(reparsed->media[1].setup, "passive");
}

TEST(SdpEngineTest, GenerateOfferRoundTrip) {
    LocalSdpParams local;
    local.iceUfrag = "offerufrag";
    local.icePwd = "offerpassword123456789012";
    local.fingerprint = "12:34:56:78:9A:BC:DE:F0:12:34:56:78:9A:BC:DE:F0:12:34:56:78:9A:BC:DE:F0:12:34:56:78:9A:BC:DE:F0";
    local.offerTracks.push_back(LocalTrackOffer{MediaKind::Audio, "0", "", MediaDirection::SendOnly, 1111, "test", {}});
    local.offerTracks.push_back(LocalTrackOffer{MediaKind::Video, "1", "", MediaDirection::SendOnly, 2222, "test", {}});

    auto generated = SdpEngine::generateOffer(local);
    auto reparsed = SdpEngine::parse(generated.offerSdp);
    ASSERT_TRUE(reparsed.has_value());
    ASSERT_EQ(reparsed->media.size(), 2u);
    EXPECT_EQ(reparsed->media[0].mid, "0");
    EXPECT_EQ(reparsed->media[1].mid, "1");
    EXPECT_EQ(reparsed->media[0].ssrcs[0].ssrc, 1111u);
    EXPECT_EQ(reparsed->media[1].ssrcs[0].ssrc, 2222u);
}
