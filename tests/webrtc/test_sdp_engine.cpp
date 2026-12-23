// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>

#include <string_view>

#include "SdpEngine.h"

using namespace framedag_webrtc;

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

TEST(SdpEngineTest, SimulcastAndRtcpFeedbackNegotiation) {
    const char* kSimulcastOffer =
        "v=0\r\n"
        "o=- 12345 2 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE 0\r\n"
        "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
        "c=IN IP4 0.0.0.0\r\n"
        "a=ice-ufrag:scufrag\r\n"
        "a=ice-pwd:scpassword12345678901234\r\n"
        "a=fingerprint:sha-256 11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00\r\n"
        "a=setup:actpass\r\n"
        "a=mid:0\r\n"
        "a=extmap:1 urn:ietf:params:rtp-hdrext:sdes:mid\r\n"
        "a=extmap:2 http://www.webrtc.org/experiments/rtp-hdrext/abs-send-time\r\n"
        "a=extmap:3 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
        "a=extmap:4 urn:ietf:params:rtp-hdrext:sdes:rtp-stream-id\r\n"
        "a=sendonly\r\n"
        "a=rtcp-mux\r\n"
        "a=rtpmap:96 VP8/90000\r\n"
        "a=rid:low send\r\n"
        "a=rid:high send\r\n"
        "a=simulcast:send low;high\r\n";

    auto offer = SdpEngine::parse(kSimulcastOffer);
    ASSERT_TRUE(offer.has_value());
    ASSERT_EQ(offer->media.size(), 1u);
    ASSERT_EQ(offer->media[0].rids.size(), 2u);
    EXPECT_EQ(offer->media[0].rids[0], "low");
    EXPECT_EQ(offer->media[0].rids[1], "high");
    EXPECT_EQ(offer->media[0].simulcastDirection, "send");

    LocalSdpParams local;
    local.iceUfrag = "answ";
    local.icePwd = "answpassword1234567890123";
    local.fingerprint = "AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99";

    auto negotiated = SdpEngine::negotiateAnswer(*offer, local);
    ASSERT_EQ(negotiated.tracks.size(), 1u);
    const auto& nt = negotiated.tracks[0];
    EXPECT_EQ(nt.remoteSsrc, 0u);
    EXPECT_EQ(nt.ridExtId, 4);
    EXPECT_EQ(nt.absSendTimeExtId, 2);
    EXPECT_EQ(nt.transportCcExtId, 3);
    ASSERT_EQ(nt.rids.size(), 2u);
    EXPECT_EQ(nt.rids[0], "low");
    EXPECT_EQ(nt.rids[1], "high");

    EXPECT_NE(negotiated.answerSdp.find("a=rid:low recv"), std::string::npos);
    EXPECT_NE(negotiated.answerSdp.find("a=rid:high recv"), std::string::npos);
    EXPECT_NE(negotiated.answerSdp.find("a=simulcast:recv low;high"), std::string::npos);
    EXPECT_NE(negotiated.answerSdp.find("a=rtcp-fb:96 nack"), std::string::npos);
    EXPECT_NE(negotiated.answerSdp.find("a=rtcp-fb:96 nack pli"), std::string::npos);
    EXPECT_NE(negotiated.answerSdp.find("a=rtcp-fb:96 ccm fir"), std::string::npos);
    EXPECT_NE(negotiated.answerSdp.find("a=rtcp-fb:96 goog-remb"), std::string::npos);
    EXPECT_NE(negotiated.answerSdp.find("a=rtcp-fb:96 transport-cc"), std::string::npos);
    EXPECT_NE(negotiated.answerSdp.find("abs-send-time"), std::string::npos);
}

TEST(SdpEngineTest, H265AndAv1PreferredCodecOffersWithSimulcast) {
    LocalSdpParams local;
    local.iceUfrag = "h265ufrag";
    local.icePwd = "h265password1234567890123";
    local.fingerprint = "12:34:56:78:9A:BC:DE:F0:12:34:56:78:9A:BC:DE:F0:12:34:56:78:9A:BC:DE:F0:12:34:56:78:9A:BC:DE:F0";
    local.offerTracks.push_back(LocalTrackOffer{
        MediaKind::Video, "v0", "", MediaDirection::SendOnly, 3333, "framedag", {"H265"}, {"q", "h", "f"}});
    local.offerTracks.push_back(LocalTrackOffer{
        MediaKind::Video, "v1", "", MediaDirection::SendOnly, 4444, "framedag", {"AV1"}, {}});

    auto generated = SdpEngine::generateOffer(local);
    ASSERT_EQ(generated.tracks.size(), 2u);
    EXPECT_EQ(generated.tracks[0].codecName, "H265");
    EXPECT_EQ(generated.tracks[0].negotiatedPayloadType, 121);
    EXPECT_EQ(generated.tracks[0].ridExtId, 4);
    EXPECT_EQ(generated.tracks[0].rids.size(), 3u);
    EXPECT_EQ(generated.tracks[1].codecName, "AV1");
    EXPECT_EQ(generated.tracks[1].negotiatedPayloadType, 35);

    EXPECT_NE(generated.offerSdp.find("a=rtpmap:121 H265/90000"), std::string::npos);
    EXPECT_NE(generated.offerSdp.find("a=rtpmap:35 AV1/90000"), std::string::npos);
    EXPECT_NE(generated.offerSdp.find("a=simulcast:send q;h;f"), std::string::npos);
    EXPECT_NE(generated.offerSdp.find("goog-remb"), std::string::npos);
}

