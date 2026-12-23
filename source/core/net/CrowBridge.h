// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_NET_CROW_BRIDGE_H_
#define FRAMEDAG_NET_CROW_BRIDGE_H_

#include <crow.h>

#include "NetHttp.h"

namespace framedag_net::crow_bridge {

[[nodiscard]] http::HttpRequest fromCrow(const crow::request& request);
void toCrow(const http::HttpResponse& response, crow::response& out);

} // namespace framedag_net::crow_bridge

#endif // FRAMEDAG_NET_CROW_BRIDGE_H_
