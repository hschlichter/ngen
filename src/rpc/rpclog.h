#pragma once

#include "rpcserver.h"

#include <string_view>

// The log events of whoever owns an RpcServer; the core has no log. RpcEndpoint, the asset server and RpcTopics log through these.
//
// A closed connection is RpcDisconnected: an event when the other end closed it or the server stopped, a warning with the reason when
// the server closed it on its own (a client that stopped reading, a failed write, a frame it couldn't read).
auto logDisconnected(std::string_view category, std::string_view name, RpcServer::ConnectionId connection, const RpcClosed& closed) -> void;
// A message send() didn't queue is RpcNotSent, a warning: `what` names it ("the answer to introspect.get"). A connection already gone is
// not logged: its close was.
auto logNotSent(std::string_view category, std::string_view name, RpcServer::ConnectionId connection, std::string_view what, const RpcSendError& error) -> void;
