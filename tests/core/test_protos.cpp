// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>

#include <string>

#include <grpcpp/grpcpp.h>

#include "audio_agent.grpc.pb.h"
#include "cluster_manager.grpc.pb.h"
#include "conference_agent.grpc.pb.h"
#include "video_agent.grpc.pb.h"
#include "webrtc_agent.grpc.pb.h"

TEST(ProtosTest, SerializeAndDeserializeCoreMessages) {
    owt::cluster_manager::JoinInfo joinInfo;
    joinInfo.set_id("worker-1");
    joinInfo.set_purpose("webrtc");
    joinInfo.mutable_info()->set_ip("127.0.0.1");
    joinInfo.mutable_info()->set_maxload(0.8);

    std::string wire;
    ASSERT_TRUE(joinInfo.SerializeToString(&wire));
    owt::cluster_manager::JoinInfo decodedJoin;
    ASSERT_TRUE(decodedJoin.ParseFromString(wire));
    EXPECT_EQ(decodedJoin.id(), "worker-1");
    EXPECT_EQ(decodedJoin.purpose(), "webrtc");
    EXPECT_EQ(decodedJoin.info().ip(), "127.0.0.1");

    owt::webrtc_agent::SignalingRequest sigReq;
    sigReq.set_id("conn-42");
    sigReq.mutable_signaling()->set_type("offer");
    sigReq.mutable_signaling()->set_sdp("v=0\r\n");
    ASSERT_TRUE(sigReq.SerializeToString(&wire));
    owt::webrtc_agent::SignalingRequest decodedSig;
    ASSERT_TRUE(decodedSig.ParseFromString(wire));
    EXPECT_EQ(decodedSig.id(), "conn-42");
    EXPECT_EQ(decodedSig.signaling().type(), "offer");

    owt::PublishRequest pubReq;
    ASSERT_TRUE(pubReq.SerializeToString(&wire));
    owt::PublishRequest decodedPub;
    ASSERT_TRUE(decodedPub.ParseFromString(wire));

    owt::InitRequest initReq;
    ASSERT_TRUE(initReq.SerializeToString(&wire));
    owt::InitRequest decodedInit;
    ASSERT_TRUE(decodedInit.ParseFromString(wire));
}

TEST(ProtosTest, CreateGrpcStubs) {
    auto channel = grpc::CreateChannel("localhost:50051", grpc::InsecureChannelCredentials());
    ASSERT_NE(channel, nullptr);

    auto clusterStub = owt::cluster_manager::ClusterManager::NewStub(channel);
    auto webrtcStub = owt::webrtc_agent::WebRTCAgent::NewStub(channel);
    auto audioStub = owt::audio_agent::AudioAgent::NewStub(channel);
    auto videoStub = owt::video_agent::VideoAgent::NewStub(channel);
    auto confStub = owt::conference_agent::ConferenceAgent::NewStub(channel);

    EXPECT_NE(clusterStub, nullptr);
    EXPECT_NE(webrtcStub, nullptr);
    EXPECT_NE(audioStub, nullptr);
    EXPECT_NE(videoStub, nullptr);
    EXPECT_NE(confStub, nullptr);
}
