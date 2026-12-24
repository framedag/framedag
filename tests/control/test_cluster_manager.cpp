// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#include <chrono>
#include <memory>
#include <thread>

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>

#include "ClusterManagerService.h"

using namespace std::chrono_literals;

TEST(ClusterManagerTest, JoinScheduleStrategiesAndTaskLifecycle)
{
    framedag_cluster::ClusterManagerConfig cfg;
    cfg.checkAlivePeriodMs = 500;
    cfg.checkAliveCount = 3;
    cfg.strategies["webrtc"] = "least-used";
    cfg.strategies["video"] = "round-robin";
    framedag_cluster::ClusterManagerService service(cfg);

    int port = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
    builder.RegisterService(&service);
    auto server = builder.BuildAndStart();
    ASSERT_NE(server, nullptr);

    auto stub = framedag::cluster_manager::ClusterManager::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(port),
                            grpc::InsecureChannelCredentials()));

    auto joinWorker = [&](const std::string& id, const std::string& purpose,
                          int grpcPort, double load, const std::string& region,
                          const std::vector<std::string>& decCodecs = {}) {
        grpc::ClientContext ctx;
        framedag::cluster_manager::JoinInfo req;
        req.set_id(id);
        req.set_purpose(purpose);
        auto* info = req.mutable_info();
        info->set_ip("127.0.0.1");
        info->set_grpcport(grpcPort);
        info->set_maxload(1.0);
        info->set_load(load);
        info->set_state(2);
        if (!region.empty()) {
            info->mutable_capacity()->add_regions(region);
        }
        for (const auto& c : decCodecs) {
            info->mutable_capacity()->mutable_video()->add_decode(c);
        }
        framedag::cluster_manager::JoinReply rep;
        ASSERT_TRUE(stub->Join(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.state(), 2);
    };

    joinWorker("w1", "webrtc", 5001, 0.8, "us");
    joinWorker("w2", "webrtc", 5002, 0.2, "eu");
    joinWorker("v1", "video", 6001, 0.1, "us", {"vp8", "h264"});
    joinWorker("v2", "video", 6002, 0.1, "us", {"vp8", "h265"});

    // GetWorkers
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_purpose("webrtc");
        framedag::cluster_manager::ListReply rep;
        ASSERT_TRUE(stub->GetWorkers(&ctx, req, &rep).ok());
        ASSERT_EQ(rep.list_size(), 2);
    }

    // least-used picks w2
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::ScheduleRequest req;
        req.set_purpose("webrtc");
        req.set_task("task-least");
        framedag::cluster_manager::JoinInfo rep;
        ASSERT_TRUE(stub->Schedule(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.id(), "w2");
    }

    // Idempotent reschedule for same task returns w2 even after w2 load increases
    {
        grpc::ClientContext lctx;
        framedag::cluster_manager::ReportRequest lreq;
        lreq.set_id("w2");
        lreq.set_load(0.95);
        framedag::SimpleReply lrep;
        ASSERT_TRUE(stub->ReportLoad(&lctx, lreq, &lrep).ok());

        grpc::ClientContext sctx;
        framedag::cluster_manager::ScheduleRequest sreq;
        sreq.set_purpose("webrtc");
        sreq.set_task("task-least");
        framedag::cluster_manager::JoinInfo srep;
        ASSERT_TRUE(stub->Schedule(&sctx, sreq, &srep).ok());
        EXPECT_EQ(srep.id(), "w2");
    }

    // Preference region="us" picks w1
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::ScheduleRequest req;
        req.set_purpose("webrtc");
        req.set_task("task-us");
        req.mutable_preference()->set_region("us");
        framedag::cluster_manager::JoinInfo rep;
        ASSERT_TRUE(stub->Schedule(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.id(), "w1");
    }

    // Video decode preference ["h265"] picks v2
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::ScheduleRequest req;
        req.set_purpose("video");
        req.set_task("task-hevc");
        req.mutable_preference()->mutable_video()->add_decode("h265");
        framedag::cluster_manager::JoinInfo rep;
        ASSERT_TRUE(stub->Schedule(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.id(), "v2");
    }

    // PickUpTasks / GetTasks / GetScheduled / LayDownTask / Unschedule / Quit
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_id("w1");
        req.add_tasks("session-42");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->PickUpTasks(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_id("w1");
        framedag::cluster_manager::ListReply rep;
        ASSERT_TRUE(stub->GetTasks(&ctx, req, &rep).ok());
        ASSERT_EQ(rep.list_size(), 1);
        EXPECT_EQ(rep.list(0), "session-42");
    }
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_purpose("webrtc");
        req.set_task("session-42");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->GetScheduled(&ctx, req, &rep).ok());
        EXPECT_EQ(rep.message(), "w1");
    }
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_id("w1");
        req.set_task("session-42");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->LayDownTask(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_id("w2");
        req.set_task("task-least");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Unschedule(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_id("w1");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->Quit(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_id("w1");
        framedag::cluster_manager::JoinInfo rep;
        EXPECT_EQ(stub->GetWorkerAttr(&ctx, req, &rep).error_code(), grpc::StatusCode::NOT_FOUND);
    }

    // ReportState=1 (initializing) excludes w2 from new schedule
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::ReportRequest req;
        req.set_id("w2");
        req.set_state(1);
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->ReportState(&ctx, req, &rep).ok());

        grpc::ClientContext sctx;
        framedag::cluster_manager::ScheduleRequest sreq;
        sreq.set_purpose("webrtc");
        sreq.set_task("new-task");
        framedag::cluster_manager::JoinInfo srep;
        EXPECT_EQ(stub->Schedule(&sctx, sreq, &srep).error_code(), grpc::StatusCode::NOT_FOUND);
    }

    service.shutdown();
    server->Shutdown();
}

TEST(ClusterManagerTest, HeartbeatTimeoutEvictsDeadWorker)
{
    framedag_cluster::ClusterManagerConfig cfg;
    cfg.checkAlivePeriodMs = 40;
    cfg.checkAliveCount = 2;
    framedag_cluster::ClusterManagerService service(cfg);

    int port = 0;
    grpc::ServerBuilder builder;
    builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
    builder.RegisterService(&service);
    auto server = builder.BuildAndStart();
    ASSERT_NE(server, nullptr);

    auto stub = framedag::cluster_manager::ClusterManager::NewStub(
        grpc::CreateChannel("127.0.0.1:" + std::to_string(port),
                            grpc::InsecureChannelCredentials()));

    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::JoinInfo req;
        req.set_id("ephemeral-1");
        req.set_purpose("audio");
        req.mutable_info()->set_ip("127.0.0.1");
        req.mutable_info()->set_grpcport(7001);
        req.mutable_info()->set_maxload(1.0);
        framedag::cluster_manager::JoinReply rep;
        ASSERT_TRUE(stub->Join(&ctx, req, &rep).ok());
    }
    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_id("ephemeral-1");
        framedag::SimpleReply rep;
        ASSERT_TRUE(stub->KeepAlive(&ctx, req, &rep).ok());
    }

    // Stop heartbeating and wait > 3 watchdog ticks.
    std::this_thread::sleep_for(250ms);

    {
        grpc::ClientContext ctx;
        framedag::cluster_manager::TaskRequest req;
        req.set_id("ephemeral-1");
        framedag::SimpleReply rep;
        EXPECT_EQ(stub->KeepAlive(&ctx, req, &rep).error_code(), grpc::StatusCode::NOT_FOUND);
    }

    service.shutdown();
    server->Shutdown();
}
