#pragma once

#include "rpcprotocol.h"
#include "rpcrecords.h"
#include "rpcresponder.h"

#include <functional>
#include <map>
#include <optional>
#include <source_location>
#include <string>
#include <vector>

// Methods an endpoint serves. Each has a name (`area.verb`), a one-line summary, typed
// parameters checked before the handler runs, and a result description. rpc.describe returns
// all of it, so clients discover the surface without reading source.
enum class RpcType {
    Bool,
    Int,
    Float, // also accepts integers
    String,
    Vec3, // [x, y, z]
    Enum, // a string from enumValues
    Array,
    Object,
    Any, // whatever JSON value; the handler checks it (a cvar's)
};

struct RpcField {
    std::string name;
    RpcType type = RpcType::String;
    bool required = false;
    std::string description;
    std::vector<std::string> enumValues;
};

// A parameter the call must give, and one it may leave out.
auto requiredField(std::string name, RpcType type, std::string description) -> RpcField;
auto optionalField(std::string name, RpcType type, std::string description) -> RpcField;

struct RpcMethodDesc {
    std::string name;
    std::string summary;
    std::vector<RpcField> params;
    std::string result; // prose: what the result holds
    // The method only reads: it changes nothing a process shows, so one that renders on demand (ngen-view idle) needn't render for it.
    bool reads = false;
};

using RpcHandler = std::function<void(const rpc::Json& params, RpcResponder responder)>;

class RpcRegistry {
public:
    // `location` is the caller's: each call's profiler zone points at where the method was added.
    auto add(RpcMethodDesc desc, RpcHandler handler, std::source_location location = std::source_location::current()) -> void;
    auto find(std::string_view name) const -> const RpcMethodDesc*;
    // Checks params against the method's schema, then runs the handler. Unknown methods fail
    // with methodNotFound, schema mismatches with invalidParams naming the field. A handler
    // that throws a JSON error fails with internalError.
    auto invoke(std::string_view name, const rpc::Json& params, RpcResponder responder) const -> void;
    auto describe() const -> rpc::Json;

private:
    struct Entry {
        RpcMethodDesc desc;
        RpcHandler handler;
        uint32_t profileNameId = 0; // each call is a detail zone named after the method (group Io)
    };
    std::map<std::string, Entry, std::less<>> methods;
};

// rpc.describe, rpc.ping and rpc.version. `kind` is the endpoint kind ("view", …).
auto registerRpcBuiltins(RpcRegistry& registry, std::string kind) -> void;

// introspect.list and introspect.get, answered from `records`, which must outlive the registry.
auto registerRpcRecords(RpcRegistry& registry, const RpcRecords& records) -> void;
