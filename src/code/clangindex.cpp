#include "clangindex.h"

#include "assethash.h"

#include <clang-c/Index.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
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

// Where a cursor is in its file: the project-relative path, byte offsets and lines of its extent's expansion.
struct Span {
    std::string path;
    unsigned begin = 0;
    unsigned end = 0;
    uint32_t line = 0;
    uint32_t endLine = 0;
};

struct Walk {
    std::string root;
    UnitResult* result = nullptr;
    // The project files' contents, read when a flow needs their text (comments, calls as written).
    std::unordered_map<std::string, std::string> texts;
    // Per function being walked: the calls and member accesses recorded, so a call seen through two cursors is one step.
    std::set<std::pair<std::string, unsigned>> callsSeen;
    std::set<unsigned> accessesSeen;
    std::set<std::string> accessKeys;
    // Per function: a local reference bound to another local (`ViewHooks& hooks = uiHooks;`), by the reference's USR, to the class USR
    // of what it is bound to.
    std::unordered_map<std::string, std::string> bindings;
    // A project-relative path per file clang opened; empty for a file outside the project.
    std::unordered_map<CXFile, std::string> paths;
    std::set<std::string> usrsSeen;
    std::set<std::tuple<std::string, std::string, std::string, EdgeKind>> referencesSeen;
    std::set<std::pair<std::string, std::string>> includesSeen;
    std::set<std::string> filesSeen;
    std::set<std::string> dependenciesSeen;
    // The unit, for the contents of the files it read.
    CXTranslationUnit unit = nullptr;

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
                size_t size = 0;
                const char* contents = clang_getFileContents(unit, file, &size);
                result->dependencyHashes.push_back(contents != nullptr ? fnv1a64(std::string_view(contents, size)) : 0);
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

    auto text(const std::string& path) -> const std::string& {
        auto it = texts.find(path);
        if (it != texts.end()) {
            return it->second;
        }
        std::ifstream in(root + "/" + path, std::ios::binary);
        std::string contents((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return texts.emplace(path, std::move(contents)).first->second;
    }

    auto span(CXCursor cursor) -> Span {
        Span out;
        CXSourceRange extent = clang_getCursorExtent(cursor);
        CXFile file = nullptr;
        unsigned line = 0;
        unsigned column = 0;
        unsigned offset = 0;
        clang_getExpansionLocation(clang_getRangeStart(extent), &file, &line, &column, &offset);
        if (file == nullptr) {
            return out;
        }
        out.path = pathOf(file);
        out.begin = offset;
        out.line = line;
        CXFile endFile = nullptr;
        clang_getExpansionLocation(clang_getRangeEnd(extent), &endFile, &line, &column, &offset);
        out.end = endFile == file ? offset : out.begin;
        out.endLine = endFile == file ? line : out.line;
        return out;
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
    // The flow being recorded (an index into the unit's flows), or -1; the item new items go under, or -1 for the top level.
    int32_t flow = -1;
    int32_t flowParent = -1;
    // Shared by the statements of one block, in order: the comment-led Block they fall in, where the previous statement ended, and the
    // member mutexes locked so far.
    int32_t group = -1;
    unsigned previousEnd = 0;
    std::vector<std::string> locks;
    // The comment above a loop or branch, for its item.
    std::string pendingComment;
    // The callee of the innermost call whose arguments are walked: what a lambda is passed to.
    std::string enclosingCall;
    // The ThreadStart item whose constructor call is walked, or -1.
    int32_t threadStart = -1;
    // The If being walked is the else of the one before it: its item is an Else, a sibling of that one's.
    bool elseIf = false;
    // Inside the arguments of a call a macro made (`LOG_EVENT(…).field(…, size())`): what is called there is the log's, not a step.
    bool inMacroCall = false;
    // Inside a loop's or branch's head: the calls made there are its condition's.
    bool inCondition = false;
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

    if (kind == NodeKind::Method) {
        CXCursor* overridden = nullptr;
        unsigned count = 0;
        clang_getOverriddenCursors(cursor, &overridden, &count);
        for (unsigned i = 0; i < count; i++) {
            auto base = toString(clang_getCursorUSR(overridden[i]));
            if (!base.empty()) {
                symbol.overrides.push_back(base);
            }
        }
        if (overridden != nullptr) {
            clang_disposeOverriddenCursors(overridden);
        }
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

// ---------------------------------------------------------------------------------------------------------------------------------------
// The flow: inside a function definition, its statements in order (calls, loops, branches, comment-led blocks, returns, thread starts),
// and the members it reads and writes with the mutexes held. Text (comments, a call as written) comes from the file, by offset.

auto isFunctionCursor(CXCursorKind kind) -> bool {
    return kind == CXCursor_FunctionDecl || kind == CXCursor_CXXMethod || kind == CXCursor_FunctionTemplate || kind == CXCursor_Constructor ||
           kind == CXCursor_Destructor || kind == CXCursor_ConversionFunction;
}

auto isLoopCursor(CXCursorKind kind) -> bool {
    return kind == CXCursor_ForStmt || kind == CXCursor_WhileStmt || kind == CXCursor_DoStmt || kind == CXCursor_CXXForRangeStmt;
}

auto isBranchCursor(CXCursorKind kind) -> bool {
    return kind == CXCursor_IfStmt || kind == CXCursor_SwitchStmt;
}

auto children(CXCursor cursor) -> std::vector<CXCursor> {
    std::vector<CXCursor> out;
    clang_visitChildren(
        cursor,
        [](CXCursor child, CXCursor /*parent*/, CXClientData data) {
            static_cast<std::vector<CXCursor>*>(data)->push_back(child);
            return CXChildVisit_Continue;
        },
        &out);
    return out;
}

// A token from a macro's body is spelled in the macro's definition, not where it expands; a macro's argument is spelled where it is written.
auto inMacroBody(CXSourceLocation location) -> bool {
    CXFile spellingFile = nullptr;
    unsigned spellingOffset = 0;
    clang_getSpellingLocation(location, &spellingFile, nullptr, nullptr, &spellingOffset);
    CXFile expansionFile = nullptr;
    unsigned expansionOffset = 0;
    clang_getExpansionLocation(location, &expansionFile, nullptr, nullptr, &expansionOffset);
    return spellingFile != expansionFile || spellingOffset != expansionOffset;
}

auto isSpace(char c) -> bool {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// Whitespace runs as one space, at most `limit` characters.
auto collapsed(std::string_view text, size_t limit) -> std::string {
    std::string out;
    bool space = false;
    for (char c : text) {
        if (isSpace(c)) {
            space = !out.empty();
            continue;
        }
        if (space) {
            out += ' ';
            space = false;
        }
        out += c;
        if (out.size() >= limit) {
            out += "…";
            break;
        }
    }
    return out;
}

// The first character after `offset` that is not whitespace, or 0.
auto nextChar(const std::string& text, unsigned offset) -> char {
    for (size_t i = offset; i < text.size(); i++) {
        if (!isSpace(text[i])) {
            return text[i];
        }
    }
    return 0;
}

auto nextText(const std::string& text, unsigned offset, size_t count) -> std::string_view {
    size_t i = offset;
    while (i < text.size() && isSpace(text[i])) {
        i++;
    }
    return std::string_view(text).substr(std::min(i, text.size()), count);
}

// Past the subscripts after `offset` (`[id]`, `[{id, call}][0]`), balanced, with the whitespace around them: where an assignment to an
// element would be.
auto pastSubscripts(const std::string& text, unsigned offset) -> unsigned {
    size_t i = offset;
    while (true) {
        while (i < text.size() && isSpace(text[i])) {
            i++;
        }
        if (i >= text.size() || text[i] != '[') {
            return (unsigned) i;
        }
        int depth = 0;
        while (i < text.size()) {
            if (text[i] == '[') {
                depth++;
            } else if (text[i] == ']') {
                depth--;
                if (depth == 0) {
                    i++;
                    break;
                }
            }
            i++;
        }
    }
}

// The text before `offset`, without the whitespace right before it.
auto previousText(const std::string& text, unsigned offset, size_t count) -> std::string_view {
    size_t end = std::min<size_t>(offset, text.size());
    while (end > 0 && isSpace(text[end - 1])) {
        end--;
    }
    size_t begin = end > count ? end - count : 0;
    return std::string_view(text).substr(begin, end - begin);
}

// A call as written: from `begin` to the parenthesis closing its arguments.
auto callText(const std::string& text, unsigned begin, unsigned end) -> std::string {
    size_t i = end;
    while (i < text.size() && isSpace(text[i])) {
        i++;
    }
    if (i < text.size() && text[i] == '(') {
        int depth = 0;
        for (; i < text.size() && i < (size_t) begin + 2000; i++) {
            if (text[i] == '(') {
                depth++;
            } else if (text[i] == ')') {
                depth--;
                if (depth == 0) {
                    end = (unsigned) i + 1;
                    break;
                }
            }
        }
    }
    if (begin >= text.size() || end <= begin) {
        return {};
    }
    return collapsed(std::string_view(text).substr(begin, std::min<size_t>(end, text.size()) - begin), 100);
}

// The `//` lines right above a statement: none when a blank line or code is between them.
auto commentAbove(const std::string& text, unsigned from, unsigned to) -> std::string {
    if (from >= to || to > text.size()) {
        return {};
    }
    std::string_view between = std::string_view(text).substr(from, to - from);
    std::vector<std::string_view> lines;
    size_t start = 0;
    while (true) {
        auto newline = between.find('\n', start);
        lines.push_back(between.substr(start, newline == std::string_view::npos ? std::string_view::npos : newline - start));
        if (newline == std::string_view::npos) {
            break;
        }
        start = newline + 1;
    }
    auto trimmed = [](std::string_view line) {
        while (!line.empty() && isSpace(line.front())) {
            line.remove_prefix(1);
        }
        while (!line.empty() && isSpace(line.back())) {
            line.remove_suffix(1);
        }
        return line;
    };
    if (lines.size() < 2 || !trimmed(lines.back()).empty()) {
        return {};
    }
    std::vector<std::string_view> comment;
    for (size_t i = lines.size() - 1; i-- > 0;) {
        auto line = trimmed(lines[i]);
        if (!line.starts_with("//")) {
            break;
        }
        line.remove_prefix(2);
        comment.push_back(trimmed(line));
    }
    std::string out;
    for (auto it = comment.rbegin(); it != comment.rend(); ++it) {
        if (!out.empty() && !it->empty()) {
            out += ' ';
        }
        out += *it;
    }
    return collapsed(out, 240);
}

// A blank line between two statements: what a comment-led block runs up to.
auto hasBlankLine(const std::string& text, unsigned from, unsigned to) -> bool {
    if (from >= to || to > text.size()) {
        return false;
    }
    std::string_view between = std::string_view(text).substr(from, to - from);
    auto first = between.find('\n');
    if (first == std::string_view::npos) {
        return false;
    }
    size_t start = first + 1;
    while (true) {
        auto newline = between.find('\n', start);
        if (newline == std::string_view::npos) {
            return false;
        }
        auto line = between.substr(start, newline - start);
        if (std::ranges::all_of(line, isSpace)) {
            return true;
        }
        start = newline + 1;
    }
}

auto flowOf(Scope& scope) -> IndexedFlow& {
    return scope.walk->result->flows[(size_t) scope.flow];
}

auto addItem(Scope& scope, FlowItem item) -> int32_t {
    auto& flow = flowOf(scope);
    item.parent = scope.flowParent;
    item.condition = scope.inCondition && (item.kind == FlowKind::Call || item.kind == FlowKind::Indirect);
    flow.items.push_back(std::move(item));
    return (int32_t) flow.items.size() - 1;
}

auto typeUsr(CXType type) -> std::string {
    if (type.kind == CXType_LValueReference || type.kind == CXType_RValueReference || type.kind == CXType_Pointer) {
        type = clang_getPointeeType(type);
    }
    CXCursor declaration = clang_getTypeDeclaration(clang_getCanonicalType(type));
    if (clang_Cursor_isNull(declaration) || clang_getCursorKind(declaration) == CXCursor_NoDeclFound) {
        return {};
    }
    return toString(clang_getCursorUSR(unspecialized(declaration)));
}

// A local, a parameter, a field or a static member: what a call's object can be.
auto isVariableCursor(CXCursorKind kind) -> bool {
    return kind == CXCursor_VarDecl || kind == CXCursor_ParmDecl || kind == CXCursor_FieldDecl;
}

// A field, or a static data member of a class: state a hand-off can go through.
auto isMemberVariable(CXCursor cursor) -> bool {
    auto kind = clang_getCursorKind(cursor);
    if (kind == CXCursor_FieldDecl) {
        return true;
    }
    if (kind != CXCursor_VarDecl) {
        return false;
    }
    return isRecordKind(clang_getCursorKind(clang_getCursorSemanticParent(cursor)));
}

// The expression under implicit conversions and parentheses.
auto unwrapped(CXCursor cursor) -> CXCursor {
    while (clang_getCursorKind(cursor) == CXCursor_UnexposedExpr || clang_getCursorKind(cursor) == CXCursor_ParenExpr) {
        auto inner = children(cursor);
        if (inner.size() != 1) {
            break;
        }
        cursor = inner.front();
    }
    return cursor;
}

// The class a member call's object is known to be: a local bound to another local, or an object (not a reference or pointer) by value.
auto receiverOf(Scope& scope, CXCursor memberRef) -> std::string {
    auto parts = children(memberRef);
    if (parts.empty()) {
        return {};
    }
    auto base = unwrapped(parts.front());
    if (clang_getCursorKind(base) != CXCursor_DeclRefExpr) {
        return {};
    }
    CXCursor variable = clang_getCursorReferenced(base);
    auto usr = toString(clang_getCursorUSR(variable));
    auto bound = scope.walk->bindings.find(usr);
    if (bound != scope.walk->bindings.end()) {
        return bound->second;
    }
    CXType type = clang_getCursorType(variable);
    if (type.kind == CXType_LValueReference || type.kind == CXType_RValueReference || type.kind == CXType_Pointer) {
        return {};
    }
    return typeUsr(type);
}

// A local reference bound to another local: `ViewHooks& hooks = uiHooks;` makes hooks' calls UiHooks' calls.
auto noteBinding(Scope& scope, CXCursor variable) -> void {
    CXType type = clang_getCursorType(variable);
    if (type.kind != CXType_LValueReference) {
        return;
    }
    for (auto child : children(variable)) {
        auto value = unwrapped(child);
        if (clang_getCursorKind(value) != CXCursor_DeclRefExpr) {
            continue;
        }
        CXCursor bound = clang_getCursorReferenced(value);
        if (clang_getCursorKind(bound) != CXCursor_VarDecl) {
            continue;
        }
        CXType boundType = clang_getCursorType(bound);
        if (boundType.kind == CXType_LValueReference || boundType.kind == CXType_Pointer) {
            continue;
        }
        auto usr = typeUsr(boundType);
        if (!usr.empty()) {
            scope.walk->bindings[toString(clang_getCursorUSR(variable))] = usr;
        }
    }
}

// The mutex a declaration locks (`std::lock_guard lock(mutex);`), or empty.
auto lockedMutex(CXCursor declaration) -> std::string {
    std::string found;
    for (auto variable : children(declaration)) {
        if (clang_getCursorKind(variable) != CXCursor_VarDecl) {
            continue;
        }
        auto typeName = toString(clang_getTypeSpelling(clang_getCursorType(variable)));
        if (typeName.find("lock_guard") == std::string::npos && typeName.find("unique_lock") == std::string::npos &&
            typeName.find("scoped_lock") == std::string::npos) {
            continue;
        }
        struct Finder {
            std::string usr;
        } finder;
        clang_visitChildren(
            variable,
            [](CXCursor child, CXCursor /*parent*/, CXClientData data) {
                auto& finder = *static_cast<Finder*>(data);
                auto kind = clang_getCursorKind(child);
                if (kind == CXCursor_MemberRefExpr || kind == CXCursor_DeclRefExpr) {
                    CXCursor referenced = clang_getCursorReferenced(child);
                    if (isMemberVariable(referenced)) {
                        finder.usr = toString(clang_getCursorUSR(referenced));
                        return CXChildVisit_Break;
                    }
                }
                return CXChildVisit_Recurse;
            },
            &finder);
        if (!finder.usr.empty()) {
            found = finder.usr;
        }
    }
    return found;
}

// A thread starts here: std::thread's or std::jthread's constructor, or a lambda put into a container of them (`workers.emplace_back(…)`).
auto startsThread(CXCursor referenced) -> bool {
    auto kind = clang_getCursorKind(referenced);
    CXCursor owner = clang_getCursorSemanticParent(referenced);
    auto ownerType = toString(clang_getTypeSpelling(clang_getCursorType(owner)));
    if (kind == CXCursor_Constructor) {
        return ownerType == "std::thread" || ownerType == "std::jthread";
    }
    auto name = toString(clang_getCursorSpelling(referenced));
    if (name != "emplace_back" && name != "push_back" && name != "emplace") {
        return false;
    }
    return ownerType.find("std::thread>") != std::string::npos || ownerType.find("std::jthread>") != std::string::npos;
}

auto recordAccess(Scope& scope, CXCursor field, Span site, AccessKind kind) -> void {
    auto& walk = *scope.walk;
    if (!walk.accessesSeen.insert(site.begin).second) {
        return;
    }
    uint32_t line = 0;
    if (walk.place(clang_getCursorLocation(field), line).empty()) {
        return;
    }
    MemberAccess access;
    access.fieldUsr = toString(clang_getCursorUSR(field));
    access.kind = kind;
    access.line = site.line;
    access.atomic = toString(clang_getTypeSpelling(clang_getCursorType(field))).find("atomic") != std::string::npos;
    access.locks = scope.locks;
    std::ranges::sort(access.locks);
    std::string key = access.fieldUsr + "|" + std::to_string((int) kind);
    for (const auto& lock : access.locks) {
        key += "|" + lock;
    }
    if (!walk.accessKeys.insert(key).second) {
        return;
    }
    flowOf(scope).accesses.push_back(std::move(access));
}

// A member variable named on its own: written when assigned, incremented or moved out, read otherwise.
auto noteMemberUse(Scope& scope, CXCursor cursor, CXCursor field) -> void {
    auto site = scope.walk->span(cursor);
    if (site.path.empty()) {
        return;
    }
    const auto& text = scope.walk->text(site.path);
    auto kind = AccessKind::Read;
    // An element assigned (`connections[id] = …`) writes the member.
    auto after = nextText(text, pastSubscripts(text, site.end), 3);
    auto before = previousText(text, site.begin, 16);
    if ((after.starts_with("=") && !after.starts_with("==")) || after.starts_with("++") || after.starts_with("--")) {
        kind = AccessKind::Write;
    }
    for (std::string_view op : {"+=", "-=", "*=", "/=", "|=", "&=", "^=", "<<=", ">>="}) {
        if (after.starts_with(op)) {
            kind = AccessKind::Write;
        }
    }
    if (before.ends_with("++") || before.ends_with("--")) {
        kind = AccessKind::Write;
    }
    if (before.ends_with("std::move(") || before.ends_with("swap(")) {
        kind = AccessKind::Take;
    }
    // std::exchange takes what is there when it leaves nothing behind (`std::exchange(slot, std::nullopt)`), and writes a new value otherwise.
    if (before.ends_with("std::exchange(")) {
        auto value = nextText(text, site.end, 24);
        kind = AccessKind::Write;
        for (std::string_view empty : {", std::nullopt", ", {}", ", nullptr", ", 0)", ", false"}) {
            if (value.starts_with(empty)) {
                kind = AccessKind::Take;
            }
        }
    }
    recordAccess(scope, field, site, kind);
}

// A method called on a member variable (`pendingChanges.clear()`, `budget.store(…)`): a const method reads it, exchange and swap take it,
// any other writes it.
auto noteMemberCall(Scope& scope, CXCursor memberRef, CXCursor method) -> void {
    auto parts = children(memberRef);
    if (parts.empty()) {
        return;
    }
    auto base = unwrapped(parts.front());
    auto baseKind = clang_getCursorKind(base);
    if (baseKind != CXCursor_MemberRefExpr && baseKind != CXCursor_DeclRefExpr) {
        return;
    }
    CXCursor field = clang_getCursorReferenced(base);
    if (!isMemberVariable(field)) {
        return;
    }
    auto name = toString(clang_getCursorSpelling(method));
    auto kind = clang_CXXMethod_isConst(method) != 0 ? AccessKind::Read : AccessKind::Write;
    // Lookups read, though a non-const member function calls their non-const overloads (`connections.find(id)`).
    for (std::string_view lookup : {"find", "count", "contains", "at", "begin", "end", "size", "empty", "front", "back", "data", "lower_bound", "upper_bound", "equal_range", "load", "test"}) {
        if (name == lookup) {
            kind = AccessKind::Read;
        }
    }
    if (name == "exchange" || name == "swap") {
        kind = AccessKind::Take;
    }
    recordAccess(scope, field, scope.walk->span(base), kind);
}

auto walkFlowChildren(CXCursor cursor, Scope scope) -> void {
    clang_visitChildren(cursor, visit, &scope);
}

// A function named in a function body: a call when an argument list follows, a step; otherwise its address taken, a hint.
auto noteFunctionRef(Scope& scope, CXCursor cursor, CXCursor referenced) -> void {
    auto& walk = *scope.walk;
    CXSourceRange extent = clang_getCursorExtent(cursor);
    if (scope.inMacroCall || inMacroBody(clang_getRangeStart(extent))) {
        return;
    }
    auto name = toString(clang_getCursorSpelling(referenced));
    if (name.starts_with("operator")) {
        return;
    }
    uint32_t line = 0;
    if (walk.place(clang_getCursorLocation(referenced), line).empty()) {
        return;
    }
    auto site = walk.span(cursor);
    if (site.path.empty()) {
        return;
    }
    referenced = unspecialized(referenced);
    auto usr = toString(clang_getCursorUSR(referenced));
    if (usr.empty()) {
        return;
    }
    const auto& text = walk.text(site.path);
    bool call = nextChar(text, site.end) == '(';
    if (!walk.callsSeen.emplace(usr, site.begin).second) {
        return;
    }
    if (scope.threadStart >= 0) {
        auto& entry = flowOf(scope).items[(size_t) scope.threadStart].calleeUsr;
        // The thread runs the lambda's last call (`threadLoop()` after `registerThread(…)`), or the function it is given.
        if (call || entry.empty()) {
            entry = usr;
        }
    }
    FlowItem item;
    item.kind = call ? FlowKind::Call : FlowKind::Address;
    item.line = site.line;
    item.endLine = site.endLine;
    item.calleeUsr = usr;
    item.text = call ? callText(text, site.begin, site.end) : collapsed(std::string_view(text).substr(site.begin, site.end - site.begin), 100);
    if (call && clang_getCursorKind(referenced) == CXCursor_CXXMethod && clang_CXXMethod_isVirtual(referenced) != 0) {
        item.isVirtual = true;
        if (clang_getCursorKind(cursor) == CXCursor_MemberRefExpr) {
            item.receiverUsr = receiverOf(scope, cursor);
        }
    }
    addItem(scope, std::move(item));
}

// A variable of function type called: a function pointer or a std::function.
auto noteIndirectCall(Scope& scope, CXCursor cursor, CXCursor referenced) -> void {
    CXType type = clang_getCanonicalType(clang_getCursorType(referenced));
    if (type.kind == CXType_Pointer) {
        type = clang_getPointeeType(type);
    }
    auto typeName = toString(clang_getTypeSpelling(clang_getCursorType(referenced)));
    bool callable = type.kind == CXType_FunctionProto || type.kind == CXType_FunctionNoProto || typeName.find("function<") != std::string::npos;
    if (!callable) {
        return;
    }
    auto site = scope.walk->span(cursor);
    if (site.path.empty() || inMacroBody(clang_getRangeStart(clang_getCursorExtent(cursor)))) {
        return;
    }
    const auto& text = scope.walk->text(site.path);
    if (nextChar(text, site.end) != '(') {
        return;
    }
    if (!scope.walk->callsSeen.emplace("indirect", site.begin).second) {
        return;
    }
    FlowItem item;
    item.kind = FlowKind::Indirect;
    item.line = site.line;
    item.endLine = site.endLine;
    item.text = callText(text, site.begin, site.end);
    addItem(scope, std::move(item));
}

// A statement or expression in a flow's function body, with `scope` its own: the items it makes, then its children under them.
auto visitFlowNode(CXCursor cursor, CXCursorKind kind, Scope& scope) -> void {
    auto& walk = *scope.walk;
    if (kind == CXCursor_CompoundStmt) {
        Scope body = scope;
        body.group = -1;
        body.previousEnd = walk.span(cursor).begin + 1;
        body.pendingComment.clear();
        walkFlowChildren(cursor, body);
        return;
    }
    if (isLoopCursor(kind) || isBranchCursor(kind)) {
        auto site = walk.span(cursor);
        auto parts = children(cursor);
        const auto& text = walk.text(site.path);
        bool hasElse = false;
        if (kind == CXCursor_IfStmt && parts.size() >= 3) {
            hasElse = previousText(text, walk.span(parts.back()).begin, 4) == "else";
        }
        size_t bodyIndex = parts.empty() ? 0 : parts.size() - (hasElse ? 2 : 1);
        std::string head;
        if (kind == CXCursor_DoStmt) {
            auto bodyEnd = parts.empty() ? site.begin : walk.span(parts.front()).end;
            head = "do … " + collapsed(std::string_view(text).substr(std::min<size_t>(bodyEnd + 1, text.size()), site.end > bodyEnd ? site.end - bodyEnd - 1 : 0), 100);
        } else if (!parts.empty()) {
            auto bodyBegin = walk.span(parts[bodyIndex]).begin;
            if (bodyBegin > site.begin && bodyBegin <= text.size()) {
                head = collapsed(std::string_view(text).substr(site.begin, bodyBegin - site.begin), 100);
            }
        }
        FlowItem item;
        item.kind = isLoopCursor(kind) ? FlowKind::Loop : FlowKind::Branch;
        item.fromMacro = inMacroBody(clang_getRangeStart(clang_getCursorExtent(cursor)));
        item.line = site.line;
        item.endLine = site.endLine;
        item.text = head;
        item.comment = scope.pendingComment;
        if (scope.elseIf) {
            item.kind = FlowKind::Else;
            item.text = "else " + head;
        }
        auto index = addItem(scope, std::move(item));
        Scope inner = scope;
        inner.flowParent = index;
        inner.pendingComment.clear();
        inner.elseIf = false;
        size_t end = hasElse ? parts.size() - 1 : parts.size();
        for (size_t i = 0; i < end; i++) {
            // The body is the last part before an else, or a do's first; the rest is the head.
            inner.inCondition = kind == CXCursor_DoStmt ? i != 0 : i != bodyIndex;
            visit(parts[i], cursor, &inner);
        }
        if (hasElse && clang_getCursorKind(parts.back()) == CXCursor_IfStmt) {
            // `else if`: a sibling of this branch, not a branch inside an else.
            Scope outer = scope;
            outer.pendingComment.clear();
            outer.elseIf = true;
            outer.inCondition = false;
            visit(parts.back(), cursor, &outer);
        } else if (hasElse) {
            auto elseSite = walk.span(parts.back());
            FlowItem elseItem;
            elseItem.kind = FlowKind::Else;
            elseItem.line = elseSite.line;
            elseItem.endLine = elseSite.endLine;
            elseItem.text = "else";
            Scope outer = scope;
            outer.pendingComment.clear();
            outer.elseIf = false;
            outer.inCondition = false;
            auto elseIndex = addItem(outer, std::move(elseItem));
            outer.flowParent = elseIndex;
            visit(parts.back(), cursor, &outer);
        }
        return;
    }
    if (kind == CXCursor_ReturnStmt) {
        auto site = walk.span(cursor);
        FlowItem item;
        item.kind = FlowKind::Return;
        item.line = site.line;
        item.endLine = site.endLine;
        if (!site.path.empty()) {
            const auto& text = walk.text(site.path);
            item.text = collapsed(std::string_view(text).substr(site.begin, site.end - site.begin), 100);
        }
        auto index = addItem(scope, std::move(item));
        Scope inner = scope;
        inner.flowParent = index;
        walkFlowChildren(cursor, inner);
        return;
    }
    if (kind == CXCursor_LambdaExpr) {
        Scope inner = scope;
        if (scope.threadStart < 0) {
            auto site = walk.span(cursor);
            FlowItem item;
            item.kind = FlowKind::Lambda;
            item.line = site.line;
            item.endLine = site.endLine;
            item.calleeUsr = scope.enclosingCall;
            inner.flowParent = addItem(scope, std::move(item));
        }
        inner.enclosingCall.clear();
        walkFlowChildren(cursor, inner);
        return;
    }
    if (kind == CXCursor_VarDecl) {
        noteBinding(scope, cursor);
    }
    if (kind == CXCursor_CallExpr) {
        CXCursor referenced = clang_getCursorReferenced(cursor);
        Scope inner = scope;
        inner.elseIf = false;
        if (inMacroBody(clang_getRangeStart(clang_getCursorExtent(cursor)))) {
            inner.inMacroCall = true;
        }
        if (!clang_Cursor_isNull(referenced) && isFunctionCursor(clang_getCursorKind(referenced))) {
            uint32_t calleeLine = 0;
            bool projectCallee = !walk.place(clang_getCursorLocation(referenced), calleeLine).empty();
            if (projectCallee) {
                inner.enclosingCall = toString(clang_getCursorUSR(unspecialized(referenced)));
            }
            auto site = walk.span(cursor);
            auto calleeName = toString(clang_getCursorSpelling(referenced));
            if ((calleeName == "make_unique" || calleeName == "make_shared") && !projectCallee && !site.path.empty() && !scope.inMacroCall &&
                clang_Cursor_getNumTemplateArguments(referenced) > 0) {
                // `std::make_unique<LogStream>(…)` constructs a LogStream: the class stands for its constructors.
                CXCursor made = clang_getTypeDeclaration(clang_getCanonicalType(clang_Cursor_getTemplateArgumentType(referenced, 0)));
                uint32_t madeLine = 0;
                if (!clang_Cursor_isNull(made) && !walk.place(clang_getCursorLocation(made), madeLine).empty()) {
                    auto usr = toString(clang_getCursorUSR(unspecialized(made)));
                    if (!usr.empty() && walk.callsSeen.emplace(usr, site.begin).second) {
                        FlowItem item;
                        item.kind = FlowKind::Call;
                        item.line = site.line;
                        item.endLine = site.endLine;
                        item.calleeUsr = usr;
                        item.text = collapsed(std::string_view(walk.text(site.path)).substr(site.begin, site.end - site.begin), 100);
                        addItem(scope, std::move(item));
                    }
                }
            }
            if (startsThread(referenced) && !site.path.empty()) {
                FlowItem item;
                item.kind = FlowKind::ThreadStart;
                item.line = site.line;
                item.endLine = site.endLine;
                item.text = collapsed(std::string_view(walk.text(site.path)).substr(site.begin, site.end - site.begin), 100);
                inner.threadStart = addItem(scope, std::move(item));
                inner.flowParent = inner.threadStart;
            } else if (clang_getCursorKind(referenced) == CXCursor_Constructor && !site.path.empty() &&
                       !inMacroBody(clang_getRangeStart(clang_getCursorExtent(cursor)))) {
                // A project class constructed: `ViewScene scene(…)` runs its constructor.
                auto usr = toString(clang_getCursorUSR(referenced));
                if (projectCallee && !scope.inMacroCall && walk.callsSeen.emplace(usr, site.begin).second) {
                    FlowItem item;
                    item.kind = FlowKind::Call;
                    item.line = site.line;
                    item.endLine = site.endLine;
                    item.calleeUsr = usr;
                    item.text = collapsed(std::string_view(walk.text(site.path)).substr(site.begin, site.end - site.begin), 100);
                    // `AssetClient assetClient;`: the class with the variable, so a constructor reads as one.
                    auto className = toString(clang_getCursorSpelling(clang_getCursorSemanticParent(referenced)));
                    if (!item.text.starts_with(className)) {
                        item.text = className + " " + item.text;
                    }
                    addItem(scope, std::move(item));
                }
            }
        }
        recordReference(scope, cursor, EdgeKind::References);
        walkFlowChildren(cursor, inner);
        return;
    }
    if (kind == CXCursor_DeclRefExpr || kind == CXCursor_MemberRefExpr) {
        recordReference(scope, cursor, EdgeKind::References);
        if (inMacroBody(clang_getRangeStart(clang_getCursorExtent(cursor)))) {
            scope.inMacroCall = true;
        }
        CXCursor referenced = clang_getCursorReferenced(cursor);
        if (!clang_Cursor_isNull(referenced)) {
            auto referencedKind = clang_getCursorKind(referenced);
            if (isFunctionCursor(referencedKind)) {
                noteFunctionRef(scope, cursor, referenced);
                if (kind == CXCursor_MemberRefExpr && referencedKind == CXCursor_CXXMethod) {
                    noteMemberCall(scope, cursor, referenced);
                }
            } else if (isVariableCursor(referencedKind)) {
                noteIndirectCall(scope, cursor, referenced);
                if (isMemberVariable(referenced)) {
                    noteMemberUse(scope, cursor, referenced);
                }
            }
        }
        walkFlowChildren(cursor, scope);
        return;
    }
    if (kind == CXCursor_TypeRef || kind == CXCursor_TemplateRef || kind == CXCursor_MemberRef) {
        recordReference(scope, cursor, EdgeKind::References);
    }
    walkFlowChildren(cursor, scope);
}

// A cursor in a flow's function body. A statement of a block gets the comment above it: a commented statement starts a Block that the
// statements after it fall in, up to the next commented one; a commented loop or branch keeps its comment and ends the Block.
auto visitFlow(CXCursor cursor, CXCursor parent, Scope& scope) -> void {
    auto kind = clang_getCursorKind(cursor);
    if (clang_getCursorKind(parent) != CXCursor_CompoundStmt) {
        Scope inner = scope;
        visitFlowNode(cursor, kind, inner);
        return;
    }
    auto& walk = *scope.walk;
    auto site = walk.span(cursor);
    std::string comment;
    if (!site.path.empty() && site.path == flowOf(scope).path) {
        const auto& text = walk.text(site.path);
        comment = commentAbove(text, scope.previousEnd, site.begin);
        if (hasBlankLine(text, scope.previousEnd, site.begin)) {
            scope.group = -1;
        }
    }
    if (site.end > scope.previousEnd) {
        scope.previousEnd = site.end;
    }
    bool structured = isLoopCursor(kind) || isBranchCursor(kind);
    int32_t own = -1;
    if (!comment.empty() && kind == CXCursor_CompoundStmt) {
        // A comment above `{ … }` names that block alone.
        FlowItem block;
        block.kind = FlowKind::Block;
        block.line = site.line;
        block.endLine = site.endLine;
        block.comment = comment;
        scope.group = -1;
        own = addItem(scope, std::move(block));
    } else if (!comment.empty() && !structured) {
        FlowItem block;
        block.kind = FlowKind::Block;
        block.line = site.line;
        block.endLine = site.endLine;
        block.comment = comment;
        scope.group = addItem(scope, std::move(block));
    } else if (!comment.empty()) {
        scope.group = -1;
    }
    Scope inner = scope;
    inner.flowParent = own >= 0 ? own : scope.group >= 0 ? scope.group
                                                         : scope.flowParent;
    inner.group = -1;
    inner.elseIf = false;
    inner.pendingComment = structured ? comment : std::string();
    visitFlowNode(cursor, kind, inner);
    if (scope.group >= 0) {
        auto& items = flowOf(scope).items;
        items[(size_t) scope.group].endLine = std::max(items[(size_t) scope.group].endLine, site.endLine);
    }
    if (kind == CXCursor_DeclStmt) {
        auto mutex = lockedMutex(cursor);
        if (!mutex.empty()) {
            scope.locks.push_back(mutex);
        }
    }
}

// Counts what decides which way a function goes, before finishFlow leaves out what has no call in it.
auto countBranches(IndexedFlow& flow) -> void {
    std::vector<uint32_t> depths(flow.items.size(), 0);
    for (size_t i = 0; i < flow.items.size(); i++) {
        const auto& item = flow.items[i];
        // An else alone decides nothing, but what is in it is a level deeper, as in the branch before it.
        bool decides = item.kind == FlowKind::Loop || item.kind == FlowKind::Branch || (item.kind == FlowKind::Else && item.text != "else");
        depths[i] = item.parent >= 0 ? depths[(size_t) item.parent] : 0;
        if (item.fromMacro) {
            continue;
        }
        if (decides || item.kind == FlowKind::Else) {
            depths[i]++;
        }
        flow.branches += decides ? 1 : 0;
        flow.nesting = std::max(flow.nesting, depths[i]);
    }
}

// Keeps the items a reader follows: calls, indirect calls, thread starts, exits, and what contains them. A function's last `return x;` at
// its top level says nothing the end of the function does not.
auto finishFlow(IndexedFlow& flow) -> void {
    auto& items = flow.items;
    std::vector<uint8_t> content(items.size(), 0);
    // A return inside a lambda leaves the lambda, not the function.
    std::vector<uint8_t> inLambda(items.size(), 0);
    for (size_t i = 0; i < items.size(); i++) {
        auto parent = items[i].parent;
        inLambda[i] = parent >= 0 && (items[(size_t) parent].kind == FlowKind::Lambda || inLambda[(size_t) parent] != 0) ? 1 : 0;
    }
    for (size_t i = items.size(); i-- > 0;) {
        auto kind = items[i].kind;
        bool own = kind == FlowKind::Call || kind == FlowKind::Indirect || kind == FlowKind::ThreadStart ||
                   (kind == FlowKind::Return && items[i].parent >= 0 && inLambda[i] == 0);
        if (own) {
            content[i] = 1;
        }
        if (content[i] != 0 && items[i].parent >= 0) {
            content[(size_t) items[i].parent] = 1;
        }
        // An else kept keeps the branch it belongs to: `else if (…)` reads only after its `if`.
        if (content[i] != 0 && items[i].kind == FlowKind::Else) {
            for (size_t j = i; j-- > 0;) {
                if (items[j].parent != items[i].parent) {
                    continue;
                }
                if (items[j].kind == FlowKind::Branch) {
                    content[j] = 1;
                    break;
                }
                if (items[j].kind != FlowKind::Else) {
                    break;
                }
            }
        }
    }
    std::vector<int32_t> remap(items.size(), -1);
    std::vector<FlowItem> kept;
    for (size_t i = 0; i < items.size(); i++) {
        bool keep = content[i] != 0 || items[i].kind == FlowKind::Address;
        if (!keep) {
            continue;
        }
        if (items[i].parent >= 0 && remap[(size_t) items[i].parent] < 0) {
            continue;
        }
        remap[i] = (int32_t) kept.size();
        FlowItem item = std::move(items[i]);
        item.parent = item.parent >= 0 ? remap[(size_t) item.parent] : -1;
        kept.push_back(std::move(item));
    }
    items = std::move(kept);
}

auto visit(CXCursor cursor, CXCursor parent, CXClientData data) -> CXChildVisitResult {
    auto& scope = *static_cast<Scope*>(data);
    if (scope.flow >= 0) {
        visitFlow(cursor, parent, scope);
        return CXChildVisit_Continue;
    }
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
            if (!usr.empty()) {
                auto& walk = *scope.walk;
                walk.callsSeen.clear();
                walk.accessesSeen.clear();
                walk.accessKeys.clear();
                walk.bindings.clear();
                IndexedFlow flow;
                flow.functionUsr = usr;
                uint32_t definitionLine = 0;
                flow.path = walk.place(clang_getCursorLocation(cursor), definitionLine);
                walk.result->flows.push_back(std::move(flow));
                inner.flow = (int32_t) walk.result->flows.size() - 1;
                inner.flowParent = -1;
                inner.group = -1;
                inner.locks.clear();
                walkChildren(cursor, inner);
                auto& walked = walk.result->flows.back();
                countBranches(walked);
                finishFlow(walked);
                if (walked.items.empty() && walked.accesses.empty() && walked.branches == 0) {
                    walk.result->flows.pop_back();
                }
                return CXChildVisit_Continue;
            }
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
    // The build's arguments are relative to the project root; the indexed tree need not be the process's working directory (a base
    // commit's worktree is not).
    std::string workingDirectory = "-working-directory=" + projectRoot;
    argv.push_back(workingDirectory.c_str());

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
    walk.unit = unit;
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
