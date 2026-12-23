// Copyright (C) <2026> OWT C++20 Refactor
//
// SPDX-License-Identifier: Apache-2.0

#ifndef OWT_NET_CROW_BRIDGE_H_
#define OWT_NET_CROW_BRIDGE_H_

#include <crow.h>

#include "NetHttp.h"

namespace owt_net::crow_bridge {

[[nodiscard]] http::HttpRequest fromCrow(const crow::request& request);
void toCrow(const http::HttpResponse& response, crow::response& out);

} // namespace owt_net::crow_bridge

#endif // OWT_NET_CROW_BRIDGE_H_
