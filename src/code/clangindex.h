#pragma once

#include "codegraph.h"

#include <cstdint>
#include <string>
#include <vector>

// One translation unit through libclang: what it declares, references and includes in the project's files. Units are independent and
// run in parallel; CodeProject merges their results by USR and by path. Files outside the project root, and under external/ and _out/,
// are not walked. See src/code/README.md, "The index".

struct IndexedSymbol {
    std::string usr;
    NodeKind kind = NodeKind::Function;
    std::string name;
    std::string qualifiedName;
    // The class, struct or union a member belongs to; empty for a symbol at namespace scope.
    std::string parentUsr;
    // The canonical (first) declaration, the same in every unit.
    std::string declarationPath;
    uint32_t declarationLine = 0;
    uint32_t declarationEndLine = 0;
    bool hasDefinition = false;
    std::string definitionPath;
    uint32_t definitionLine = 0;
    uint32_t definitionEndLine = 0;
    // A method: the methods it overrides (clang_getOverriddenCursors), by USR.
    std::vector<std::string> overrides;
};

// One statement of a function's flow, in source order. Items form a tree through `parent`; a parent comes before its children.
enum class FlowKind : uint8_t {
    // A call to a project function.
    Call,
    // for, while, do, range-for: its condition is `text`, its body the children.
    Loop,
    // if or switch: its condition is `text`; the then-branch (and the condition's calls) are the children.
    Branch,
    // The else of the Branch before it.
    Else,
    // Statements led by a comment: `comment` names the block, the statements up to the next commented one are its children.
    Block,
    Return,
    // A thread started here (std::thread, std::jthread, or one put in a container of them): `calleeUsr` is its entry function, the
    // lambda's statements its children.
    ThreadStart,
    // A lambda: `calleeUsr` is the function it is passed to, its statements the children. Whether they run now, later or on another
    // thread is the callee's business.
    Lambda,
    // A call through a function pointer or a std::function: no static callee.
    Indirect,
    // A function named without being called (a handler passed on, `&RpcServer::ioLoop`): not a step, the hint an Indirect step gives.
    Address,
};

struct FlowItem {
    FlowKind kind = FlowKind::Call;
    // The enclosing item; -1 at the function's top level.
    int32_t parent = -1;
    uint32_t line = 0;
    uint32_t endLine = 0;
    std::string calleeUsr;
    // The call as written, or a loop's or branch's head, whitespace collapsed, at most 100 characters.
    std::string text;
    // The comment block right above the statement, `//` and line breaks removed.
    std::string comment;
    // The callee is virtual; `receiverUsr` is the class the object is known to be, when the walk knows it (a reference bound to a local).
    bool isVirtual = false;
    std::string receiverUsr;
    // A call made in a loop's or branch's head (its condition, a for's init and increment, a range-for's range): it decides the enclosing
    // item rather than being one of its steps.
    bool condition = false;
    // A loop or branch a macro made: not one the function's own code has, so not counted. Known only during the walk, not cached.
    bool fromMacro = false;
};

enum class AccessKind : uint8_t {
    Read,
    Write,
    // Moved, exchanged or swapped out: how a consumer takes what another thread left.
    Take,
};

// A member read or written in a function, with the mutexes held there.
struct MemberAccess {
    std::string fieldUsr;
    AccessKind kind = AccessKind::Read;
    uint32_t line = 0;
    bool atomic = false;
    // Member mutexes locked by a lock_guard, unique_lock or scoped_lock earlier in an enclosing block.
    std::vector<std::string> locks;
};

struct IndexedFlow {
    std::string functionUsr;
    // The project-relative path the definition is in.
    std::string path;
    // Every if, else if, switch and loop written in it (a macro's are not), also those the items leave out for having no call in them, and how deep they nest.
    uint32_t branches = 0;
    uint32_t nesting = 0;
    std::vector<FlowItem> items;
    std::vector<MemberAccess> accesses;
};

struct IndexedReference {
    std::string fromUsr;
    std::string toUsr;
    // The project-relative path the reference is written in.
    std::string sitePath;
    EdgeKind kind = EdgeKind::References;
};

struct IndexedInclude {
    std::string from;
    std::string to;
};

struct UnitResult {
    std::string source;
    std::string target;
    bool parsed = false;
    uint32_t errors = 0;
    std::string firstError;
    double ms = 0.0;
    std::vector<IndexedSymbol> symbols;
    std::vector<IndexedReference> references;
    std::vector<IndexedInclude> includes;
    // One per function definition walked, in the order met.
    std::vector<IndexedFlow> flows;
    // Every project file the unit read, project-relative.
    std::vector<std::string> files;
    // Every file under the project root the unit read, external/ and _out/ included, project-relative: what the index cache checks.
    std::vector<std::string> dependencies;
    // Per dependency, the hash (FNV-1a 64) of the contents libclang parsed, not of the file as it is later: a file changed during the parse
    // leaves an entry that is stale.
    std::vector<uint64_t> dependencyHashes;
};

// Parses `source` with `arguments` (the compiler first, the source last) and walks it. `compiler` replaces the first argument: the
// compiler's absolute path, from which libclang's driver finds its builtin headers and the C++ library; from a bare name ("clang++") it
// finds neither. Runs on any thread; each call has its own CXIndex.
auto indexUnit(const std::string& projectRoot, const std::string& target, const std::string& source, const std::vector<std::string>& arguments, const std::string& compiler) -> UnitResult;
// A program's absolute path, looked up on PATH in this process (no shell, no child process); the name itself when it is not found.
auto resolveOnPath(const std::string& program) -> std::string;
// libclang's version string ("clang version 23.1.7").
auto libclangVersion() -> std::string;
