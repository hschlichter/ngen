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
    // Every project file the unit read, project-relative.
    std::vector<std::string> files;
    // Every file under the project root the unit read, external/ and _out/ included, project-relative: what the index cache checks.
    std::vector<std::string> dependencies;
};

// Parses `source` with `arguments` (the compiler first, the source last) and walks it. `compiler` replaces the first argument: the
// compiler's absolute path, from which libclang's driver finds its builtin headers and the C++ library; from a bare name ("clang++") it
// finds neither. Runs on any thread; each call has its own CXIndex.
auto indexUnit(const std::string& projectRoot, const std::string& target, const std::string& source, const std::vector<std::string>& arguments, const std::string& compiler) -> UnitResult;
// A program's absolute path, looked up on PATH in this process (no shell, no child process); the name itself when it is not found.
auto resolveOnPath(const std::string& program) -> std::string;
// libclang's version string ("clang version 23.1.7").
auto libclangVersion() -> std::string;
