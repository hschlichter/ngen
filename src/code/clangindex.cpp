#include "clangindex.h"

#include <clang-c/Index.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_map>

namespace {

auto toString(CXString text) -> std::string {
    const char* chars = clang_getCString(text);
    std::string out = chars != nullptr ? chars : "";
    clang_disposeString(text);
    return out;
}

struct Walk {
    std::string root;
    UnitResult* result = nullptr;
    // A project-relative path per file clang opened; empty for a file outside the project.
    std::unordered_map<CXFile, std::string> paths;
    std::set<std::string> usrsSeen;
    std::set<std::tuple<std::string, std::string, std::string, EdgeKind>> referencesSeen;
    std::set<std::pair<std::string, std::string>> includesSeen;
    std::set<std::string> filesSeen;
    std::set<std::string> dependenciesSeen;

    auto pathOf(CXFile file) -> const std::string& {
        auto it = paths.find(file);
        if (it != paths.end()) {
            return it->second;
        }
        std::string path = toString(clang_File_tryGetRealPathName(file));
        if (path.empty()) {
            path = toString(clang_getFileName(file));
        }
        std::string relative;
        if (path.starts_with(root) && path.size() > root.size() && path[root.size()] == '/') {
            relative = path.substr(root.size() + 1);
            if (dependenciesSeen.insert(relative).second) {
                result->dependencies.push_back(relative);
            }
            if (relative.starts_with("external/") || relative.starts_with("_out/")) {
                relative.clear();
            }
        }
        if (!relative.empty() && filesSeen.insert(relative).second) {
            result->files.push_back(relative);
        }
        return paths.emplace(file, relative).first->second;
    }

    // The project-relative path and line of a location, or an empty path when it is outside the project.
    auto place(CXSourceLocation location, uint32_t& line) -> std::string {
        CXFile file = nullptr;
        unsigned lineNumber = 0;
        unsigned column = 0;
        unsigned offset = 0;
        clang_getExpansionLocation(location, &file, &lineNumber, &column, &offset);
        line = lineNumber;
        if (file == nullptr) {
            return {};
        }
        return pathOf(file);
    }
};

struct Scope {
    Walk* walk = nullptr;
    // The symbol whose body or members are being walked; references are from it.
    std::string current;
    // Inside a function body: declarations there are locals, not symbols.
    bool inFunction = false;
};

auto isRecordKind(CXCursorKind kind) -> bool {
    return kind == CXCursor_ClassDecl || kind == CXCursor_StructDecl || kind == CXCursor_UnionDecl || kind == CXCursor_ClassTemplate;
}

auto symbolKind(CXCursor cursor, NodeKind& out) -> bool {
    auto kind = clang_getCursorKind(cursor);
    if (kind == CXCursor_ClassTemplate) {
        kind = clang_getTemplateCursorKind(cursor);
    }
    if (kind == CXCursor_FunctionTemplate) {
        auto parentKind = clang_getCursorKind(clang_getCursorSemanticParent(cursor));
        out = isRecordKind(parentKind) ? NodeKind::Method : NodeKind::Function;
        return true;
    }
    switch (kind) {
        case CXCursor_ClassDecl:
            out = NodeKind::Class;
            return true;
        case CXCursor_StructDecl:
            out = NodeKind::Struct;
            return true;
        case CXCursor_UnionDecl:
            out = NodeKind::Union;
            return true;
        case CXCursor_EnumDecl:
            out = NodeKind::Enum;
            return true;
        case CXCursor_FunctionDecl:
            out = NodeKind::Function;
            return true;
        case CXCursor_CXXMethod:
        case CXCursor_Constructor:
        case CXCursor_Destructor:
        case CXCursor_ConversionFunction:
            out = NodeKind::Method;
            return true;
        case CXCursor_FieldDecl:
            out = NodeKind::Field;
            return true;
        case CXCursor_VarDecl:
            out = NodeKind::Variable;
            return true;
        case CXCursor_TypedefDecl:
        case CXCursor_TypeAliasDecl:
        case CXCursor_TypeAliasTemplateDecl:
            out = NodeKind::TypeAlias;
            return true;
        default:
            return false;
    }
}

auto isFunctionKind(NodeKind kind) -> bool {
    return kind == NodeKind::Function || kind == NodeKind::Method;
}

auto qualifiedName(CXCursor cursor) -> std::string {
    std::string name = toString(clang_getCursorSpelling(cursor));
    CXCursor parent = clang_getCursorSemanticParent(cursor);
    while (!clang_Cursor_isNull(parent) && clang_getCursorKind(parent) != CXCursor_TranslationUnit) {
        auto kind = clang_getCursorKind(parent);
        if (kind == CXCursor_Namespace || isRecordKind(kind) || kind == CXCursor_EnumDecl) {
            std::string part = toString(clang_getCursorSpelling(parent));
            if (part.empty()) {
                part = "(anonymous)";
            }
            name = part + "::" + name;
        }
        parent = clang_getCursorSemanticParent(parent);
    }
    return name;
}

// The template a specialization was made from, so uses of `addPass<T>` count against `addPass`.
auto unspecialized(CXCursor cursor) -> CXCursor {
    CXCursor pattern = clang_getSpecializedCursorTemplate(cursor);
    if (!clang_Cursor_isNull(pattern)) {
        return pattern;
    }
    return cursor;
}

auto recordSymbol(Scope& scope, CXCursor cursor, NodeKind kind) -> std::string {
    auto& walk = *scope.walk;
    std::string usr = toString(clang_getCursorUSR(cursor));
    if (usr.empty()) {
        return {};
    }
    std::string name = toString(clang_getCursorSpelling(cursor));
    if (name.empty()) {
        return {};
    }

    IndexedSymbol symbol;
    symbol.usr = usr;
    symbol.kind = kind;
    symbol.name = name;
    symbol.qualifiedName = qualifiedName(cursor);
    CXCursor parent = clang_getCursorSemanticParent(cursor);
    if (isRecordKind(clang_getCursorKind(parent))) {
        symbol.parentUsr = toString(clang_getCursorUSR(parent));
    }

    CXCursor canonical = clang_getCanonicalCursor(cursor);
    CXSourceRange canonicalExtent = clang_getCursorExtent(canonical);
    uint32_t line = 0;
    symbol.declarationPath = walk.place(clang_getRangeStart(canonicalExtent), line);
    symbol.declarationLine = line;
    walk.place(clang_getRangeEnd(canonicalExtent), line);
    symbol.declarationEndLine = line;
    if (symbol.declarationPath.empty()) {
        symbol.declarationPath = walk.place(clang_getCursorLocation(cursor), line);
        symbol.declarationLine = line;
        symbol.declarationEndLine = line;
    }

    if (clang_isCursorDefinition(cursor) != 0) {
        CXSourceRange extent = clang_getCursorExtent(cursor);
        symbol.hasDefinition = true;
        symbol.definitionPath = walk.place(clang_getRangeStart(extent), line);
        symbol.definitionLine = line;
        walk.place(clang_getRangeEnd(extent), line);
        symbol.definitionEndLine = line;
    }

    // A symbol seen again in the same unit adds nothing unless this sighting is its definition.
    if (!walk.usrsSeen.insert(usr).second && !symbol.hasDefinition) {
        return usr;
    }
    walk.result->symbols.push_back(std::move(symbol));
    return usr;
}

auto recordReference(Scope& scope, CXCursor cursor, EdgeKind kind) -> void {
    if (scope.current.empty()) {
        return;
    }
    CXCursor referenced = clang_getCursorReferenced(cursor);
    if (clang_Cursor_isNull(referenced) || clang_isInvalid(clang_getCursorKind(referenced)) != 0) {
        return;
    }
    referenced = unspecialized(referenced);
    uint32_t line = 0;
    std::string targetPath = scope.walk->place(clang_getCursorLocation(referenced), line);
    if (targetPath.empty()) {
        return;
    }
    std::string usr = toString(clang_getCursorUSR(referenced));
    if (usr.empty() || usr == scope.current) {
        return;
    }
    std::string site = scope.walk->place(clang_getCursorLocation(cursor), line);
    if (site.empty()) {
        return;
    }
    if (!scope.walk->referencesSeen.emplace(scope.current, usr, site, kind).second) {
        return;
    }
    scope.walk->result->references.push_back(IndexedReference{
        .fromUsr = scope.current,
        .toUsr = usr,
        .sitePath = site,
        .kind = kind,
    });
}

auto visit(CXCursor cursor, CXCursor parent, CXClientData data) -> CXChildVisitResult;

auto walkChildren(CXCursor cursor, Scope scope) -> void {
    clang_visitChildren(cursor, visit, &scope);
}

auto visit(CXCursor cursor, CXCursor /*parent*/, CXClientData data) -> CXChildVisitResult {
    auto& scope = *static_cast<Scope*>(data);
    auto kind = clang_getCursorKind(cursor);

    // Only the project's own code is walked: a declaration in a system or vendored header is skipped with everything in it.
    uint32_t line = 0;
    std::string path = scope.walk->place(clang_getCursorLocation(cursor), line);
    if (path.empty() && !scope.inFunction) {
        return CXChildVisit_Continue;
    }

    if (kind == CXCursor_Namespace || kind == CXCursor_LinkageSpec || kind == CXCursor_UnexposedDecl) {
        walkChildren(cursor, scope);
        return CXChildVisit_Continue;
    }
    if (kind == CXCursor_CXXBaseSpecifier) {
        recordReference(scope, cursor, EdgeKind::Inherits);
        return CXChildVisit_Continue;
    }
    if (kind == CXCursor_DeclRefExpr || kind == CXCursor_MemberRefExpr || kind == CXCursor_TypeRef || kind == CXCursor_TemplateRef ||
        kind == CXCursor_MemberRef || kind == CXCursor_CallExpr) {
        recordReference(scope, cursor, EdgeKind::References);
        walkChildren(cursor, scope);
        return CXChildVisit_Continue;
    }
    if (kind == CXCursor_EnumConstantDecl || kind == CXCursor_ClassTemplatePartialSpecialization) {
        return CXChildVisit_Continue;
    }

    NodeKind symbolKindValue = NodeKind::Function;
    if (!scope.inFunction && symbolKind(cursor, symbolKindValue)) {
        // A variable or alias inside a function is a local; the walker never gets here for those, since inFunction is set.
        std::string usr = recordSymbol(scope, cursor, symbolKindValue);
        Scope inner = scope;
        if (!usr.empty()) {
            if (isType(symbolKindValue) || clang_isCursorDefinition(cursor) != 0) {
                inner.current = usr;
            }
        }
        if (isFunctionKind(symbolKindValue)) {
            if (clang_isCursorDefinition(cursor) == 0) {
                // A declaration's parameter and return types still reference what they name.
                walkChildren(cursor, inner);
                return CXChildVisit_Continue;
            }
            inner.inFunction = true;
        }
        if ((symbolKindValue == NodeKind::Field || symbolKindValue == NodeKind::Variable || symbolKindValue == NodeKind::TypeAlias) &&
            !usr.empty()) {
            // A field's type is a reference from its class, not from the field alone.
            inner.current = scope.current.empty() ? usr : scope.current;
        }
        walkChildren(cursor, inner);
        return CXChildVisit_Continue;
    }

    walkChildren(cursor, scope);
    return CXChildVisit_Continue;
}

auto visitInclusion(CXFile included, CXSourceLocation* stack, unsigned depth, CXClientData data) -> void {
    auto& walk = *static_cast<Walk*>(data);
    // Every file the unit read passes here once, the source itself at depth 0; pathOf notes it as a dependency.
    const std::string to = walk.pathOf(included);
    if (depth == 0) {
        return;
    }
    if (to.empty()) {
        return;
    }
    uint32_t line = 0;
    std::string from = walk.place(stack[0], line);
    if (from.empty() || from == to) {
        return;
    }
    if (walk.includesSeen.emplace(from, to).second) {
        walk.result->includes.push_back(IndexedInclude{.from = from, .to = to});
    }
}

} // namespace

auto indexUnit(const std::string& projectRoot, const std::string& target, const std::string& source, const std::vector<std::string>& arguments, const std::string& compiler) -> UnitResult {
    auto start = std::chrono::steady_clock::now();
    UnitResult result;
    result.source = source;
    result.target = target;

    std::vector<const char*> argv;
    argv.reserve(arguments.size() + 1);
    for (const auto& argument : arguments) {
        argv.push_back(argv.empty() && !compiler.empty() ? compiler.c_str() : argument.c_str());
    }
    // The build's warnings are its own business; the index wants only what fails to parse.
    argv.push_back("-Wno-everything");

    CXIndex index = clang_createIndex(0, 0);
    CXTranslationUnit unit = nullptr;
    unsigned options = CXTranslationUnit_KeepGoing;
    auto error = clang_parseTranslationUnit2FullArgv(index, nullptr, argv.data(), (int) argv.size(), nullptr, 0, options, &unit);
    if (error != CXError_Success || unit == nullptr) {
        result.firstError = "libclang could not parse the unit";
        result.errors = 1;
        clang_disposeIndex(index);
        return result;
    }
    result.parsed = true;

    unsigned diagnostics = clang_getNumDiagnostics(unit);
    for (unsigned i = 0; i < diagnostics; i++) {
        CXDiagnostic diagnostic = clang_getDiagnostic(unit, i);
        auto severity = clang_getDiagnosticSeverity(diagnostic);
        if (severity >= CXDiagnostic_Error) {
            result.errors++;
            if (result.firstError.empty()) {
                result.firstError = toString(clang_formatDiagnostic(diagnostic, clang_defaultDiagnosticDisplayOptions()));
            }
        }
        clang_disposeDiagnostic(diagnostic);
    }

    Walk walk;
    walk.root = projectRoot;
    walk.result = &result;
    clang_getInclusions(unit, visitInclusion, &walk);
    Scope scope;
    scope.walk = &walk;
    walkChildren(clang_getTranslationUnitCursor(unit), scope);

    clang_disposeTranslationUnit(unit);
    clang_disposeIndex(index);
    result.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return result;
}

auto resolveOnPath(const std::string& program) -> std::string {
    if (program.find('/') != std::string::npos) {
        return program;
    }
    const char* path = std::getenv("PATH");
    if (path == nullptr) {
        return program;
    }
    std::string_view rest = path;
    while (!rest.empty()) {
        auto colon = rest.find(':');
        auto folder = rest.substr(0, colon);
        if (!folder.empty()) {
            auto candidate = std::filesystem::path(folder) / program;
            std::error_code error;
            if (std::filesystem::is_regular_file(candidate, error) && access(candidate.c_str(), X_OK) == 0) {
                return candidate.string();
            }
        }
        if (colon == std::string_view::npos) {
            break;
        }
        rest = rest.substr(colon + 1);
    }
    return program;
}

auto libclangVersion() -> std::string {
    return toString(clang_getClangVersion());
}
