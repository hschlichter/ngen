#include "indexcache.h"

#include "assethash.h"

#include <chrono>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <system_error>
#include <unistd.h>

namespace {

// "NGCU" and the format: a change to the layout below, or to what the walk records, bumps the version and every entry goes stale.
constexpr uint32_t cacheMagic = 0x5543474e;
constexpr uint32_t cacheVersion = 7;

// Little-endian fields, strings as a length and bytes. The body's strings go through a table, since USRs and paths repeat.
class Writer {
public:
    auto u8(uint8_t value) -> void {
        bytes.push_back((char) value);
    }
    auto u32(uint32_t value) -> void {
        raw(&value, sizeof(value));
    }
    auto u64(uint64_t value) -> void {
        raw(&value, sizeof(value));
    }
    auto f64(double value) -> void {
        raw(&value, sizeof(value));
    }
    auto text(const std::string& value) -> void {
        u32((uint32_t) value.size());
        bytes.append(value);
    }
    auto raw(const void* data, size_t size) -> void {
        bytes.append(static_cast<const char*>(data), size);
    }
    std::string bytes;
};

class StringTable {
public:
    auto index(const std::string& value) -> uint32_t {
        auto [it, added] = indices.try_emplace(value, (uint32_t) strings.size());
        if (added) {
            strings.push_back(value);
        }
        return it->second;
    }
    std::unordered_map<std::string, uint32_t> indices;
    std::vector<std::string> strings;
};

class Reader {
public:
    Reader(const char* data, size_t size) : cursor(data), end(data + size) {
    }
    auto u8(uint8_t& value) -> bool {
        return raw(&value, sizeof(value));
    }
    auto u32(uint32_t& value) -> bool {
        return raw(&value, sizeof(value));
    }
    auto u64(uint64_t& value) -> bool {
        return raw(&value, sizeof(value));
    }
    auto f64(double& value) -> bool {
        return raw(&value, sizeof(value));
    }
    auto text(std::string& value) -> bool {
        uint32_t size = 0;
        if (!u32(size) || (size_t) (end - cursor) < size) {
            return false;
        }
        value.assign(cursor, size);
        cursor += size;
        return true;
    }
    // The bytes not read yet.
    auto left() const -> size_t {
        return (size_t) (end - cursor);
    }
    auto raw(void* data, size_t size) -> bool {
        if ((size_t) (end - cursor) < size) {
            return false;
        }
        std::memcpy(data, cursor, size);
        cursor += size;
        return true;
    }

private:
    const char* cursor;
    const char* end;
};

auto readFile(const std::filesystem::path& path, std::string& bytes) -> bool {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

// The body: a string table, then the unit's fields with strings as indices into it.
auto writeBody(Writer& out, const UnitResult& result) -> void {
    StringTable table;
    Writer fields;
    auto string = [&](const std::string& value) {
        fields.u32(table.index(value));
    };
    string(result.source);
    string(result.target);
    fields.u32(result.errors);
    string(result.firstError);
    fields.u32((uint32_t) result.symbols.size());
    for (const auto& symbol : result.symbols) {
        string(symbol.usr);
        fields.u8((uint8_t) symbol.kind);
        string(symbol.name);
        string(symbol.qualifiedName);
        string(symbol.parentUsr);
        string(symbol.declarationPath);
        fields.u32(symbol.declarationLine);
        fields.u32(symbol.declarationEndLine);
        fields.u8(symbol.hasDefinition ? 1 : 0);
        string(symbol.definitionPath);
        fields.u32(symbol.definitionLine);
        fields.u32(symbol.definitionEndLine);
        fields.u32((uint32_t) symbol.overrides.size());
        for (const auto& base : symbol.overrides) {
            string(base);
        }
    }
    fields.u32((uint32_t) result.references.size());
    for (const auto& reference : result.references) {
        string(reference.fromUsr);
        string(reference.toUsr);
        string(reference.sitePath);
        fields.u8((uint8_t) reference.kind);
    }
    fields.u32((uint32_t) result.includes.size());
    for (const auto& include : result.includes) {
        string(include.from);
        string(include.to);
    }
    fields.u32((uint32_t) result.flows.size());
    for (const auto& flow : result.flows) {
        string(flow.functionUsr);
        string(flow.path);
        fields.u32(flow.branches);
        fields.u32(flow.nesting);
        fields.u32((uint32_t) flow.items.size());
        for (const auto& item : flow.items) {
            fields.u8((uint8_t) item.kind);
            fields.u32((uint32_t) item.parent);
            fields.u32(item.line);
            fields.u32(item.endLine);
            string(item.calleeUsr);
            string(item.text);
            string(item.comment);
            fields.u8(item.isVirtual ? 1 : 0);
            string(item.receiverUsr);
            fields.u8(item.condition ? 1 : 0);
        }
        fields.u32((uint32_t) flow.accesses.size());
        for (const auto& access : flow.accesses) {
            string(access.fieldUsr);
            fields.u8((uint8_t) access.kind);
            fields.u32(access.line);
            fields.u8(access.atomic ? 1 : 0);
            fields.u32((uint32_t) access.locks.size());
            for (const auto& lock : access.locks) {
                string(lock);
            }
        }
    }
    fields.u32((uint32_t) result.files.size());
    for (const auto& file : result.files) {
        string(file);
    }
    fields.u32((uint32_t) result.dependencies.size());
    for (const auto& dependency : result.dependencies) {
        string(dependency);
    }

    out.u32((uint32_t) table.strings.size());
    for (const auto& value : table.strings) {
        out.text(value);
    }
    out.raw(fields.bytes.data(), fields.bytes.size());
}

auto readBody(Reader& in, UnitResult& result) -> bool {
    uint32_t count = 0;
    // Every string and every element below takes 4 bytes or more: a count larger than the bytes left can only be a damaged file, and is
    // refused before anything is made that large.
    if (!in.u32(count) || (uint64_t) count * 4 > in.left()) {
        return false;
    }
    std::vector<std::string> table(count);
    for (auto& value : table) {
        if (!in.text(value)) {
            return false;
        }
    }
    bool ok = true;
    auto string = [&](std::string& value) {
        uint32_t index = 0;
        if (!in.u32(index) || index >= table.size()) {
            ok = false;
            return;
        }
        value = table[index];
    };
    auto byte = [&]() -> uint8_t {
        uint8_t value = 0;
        if (!in.u8(value)) {
            ok = false;
        }
        return value;
    };
    auto number = [&]() -> uint32_t {
        uint32_t value = 0;
        if (!in.u32(value)) {
            ok = false;
        }
        return value;
    };
    auto elements = [&]() -> uint32_t {
        auto value = number();
        if ((uint64_t) value * 4 > in.left()) {
            ok = false;
            return 0;
        }
        return value;
    };

    string(result.source);
    string(result.target);
    result.errors = number();
    string(result.firstError);
    result.symbols.resize(elements());
    for (auto& symbol : result.symbols) {
        string(symbol.usr);
        symbol.kind = (NodeKind) byte();
        string(symbol.name);
        string(symbol.qualifiedName);
        string(symbol.parentUsr);
        string(symbol.declarationPath);
        symbol.declarationLine = number();
        symbol.declarationEndLine = number();
        symbol.hasDefinition = byte() != 0;
        string(symbol.definitionPath);
        symbol.definitionLine = number();
        symbol.definitionEndLine = number();
        symbol.overrides.resize(elements());
        if (!ok || symbol.overrides.size() > 4096) {
            return false;
        }
        for (auto& base : symbol.overrides) {
            string(base);
        }
        if (!ok) {
            return false;
        }
    }
    result.references.resize(elements());
    for (auto& reference : result.references) {
        string(reference.fromUsr);
        string(reference.toUsr);
        string(reference.sitePath);
        reference.kind = (EdgeKind) byte();
        if (!ok) {
            return false;
        }
    }
    result.includes.resize(elements());
    for (auto& include : result.includes) {
        string(include.from);
        string(include.to);
    }
    result.flows.resize(elements());
    for (auto& flow : result.flows) {
        string(flow.functionUsr);
        string(flow.path);
        flow.branches = number();
        flow.nesting = number();
        flow.items.resize(elements());
        if (!ok) {
            return false;
        }
        for (size_t index = 0; index < flow.items.size(); index++) {
            auto& item = flow.items[index];
            item.kind = (FlowKind) byte();
            item.parent = (int32_t) number();
            // An item's parent comes before it, or it has none (-1): the flow's readers index the items by it.
            if (item.parent < -1 || item.parent >= (int32_t) index) {
                return false;
            }
            item.line = number();
            item.endLine = number();
            string(item.calleeUsr);
            string(item.text);
            string(item.comment);
            item.isVirtual = byte() != 0;
            string(item.receiverUsr);
            item.condition = byte() != 0;
            if (!ok) {
                return false;
            }
        }
        flow.accesses.resize(elements());
        if (!ok) {
            return false;
        }
        for (auto& access : flow.accesses) {
            string(access.fieldUsr);
            access.kind = (AccessKind) byte();
            access.line = number();
            access.atomic = byte() != 0;
            access.locks.resize(elements());
            if (!ok || access.locks.size() > 64) {
                return false;
            }
            for (auto& lock : access.locks) {
                string(lock);
            }
        }
    }
    result.files.resize(elements());
    for (auto& file : result.files) {
        string(file);
    }
    result.dependencies.resize(elements());
    for (auto& dependency : result.dependencies) {
        string(dependency);
    }
    result.parsed = ok;
    return ok;
}

} // namespace

IndexCache::IndexCache(std::filesystem::path folder, std::filesystem::path seed, std::string projectRoot, std::string compiler, std::string libclang)
    : entries(std::move(folder)), seedEntries(std::move(seed)), root(std::move(projectRoot)), compilerPath(std::move(compiler)), libclangVersion(std::move(libclang)) {
}

auto IndexCache::keyOf(const std::string& source, const std::vector<std::string>& arguments) const -> uint64_t {
    uint64_t hash = fnv1a64Seed;
    auto add = [&hash](std::string_view text) {
        hash = fnv1a64(text, hash);
        hash = fnv1a64(std::string_view("\0", 1), hash);
    };
    add(std::to_string(cacheVersion));
    add(libclangVersion);
    add(compilerPath);
    add(source);
    for (const auto& argument : arguments) {
        add(argument);
    }
    return hash;
}

auto IndexCache::entryPath(const std::string& source) const -> std::filesystem::path {
    return entries / (hashText(fnv1a64(source)) + ".unit");
}

auto IndexCache::fileHash(const std::string& relative) -> uint64_t {
    {
        std::lock_guard lock(hashMutex);
        auto it = hashes.find(relative);
        if (it != hashes.end()) {
            return it->second;
        }
    }
    // Hashed outside the lock: two units may hash the same file at once, and agree.
    auto hash = hashFile(root + "/" + relative).value_or(0);
    std::lock_guard lock(hashMutex);
    hashes.emplace(relative, hash);
    return hash;
}

auto IndexCache::readEntry(const std::filesystem::path& path, const std::string& source, const std::vector<std::string>& arguments, Outcome& outcome)
    -> std::optional<UnitResult> {
    std::string bytes;
    if (!readFile(path, bytes)) {
        outcome = Outcome::Missing;
        return std::nullopt;
    }
    Reader in(bytes.data(), bytes.size());
    uint32_t magic = 0;
    uint32_t version = 0;
    uint64_t key = 0;
    uint32_t dependencies = 0;
    bool header = in.u32(magic) && in.u32(version) && in.u64(key) && in.u32(dependencies);
    if (!header || magic != cacheMagic || version != cacheVersion || key != keyOf(source, arguments)) {
        outcome = Outcome::Stale;
        return std::nullopt;
    }
    for (uint32_t i = 0; i < dependencies; i++) {
        std::string dependency;
        uint64_t hash = 0;
        if (!in.text(dependency) || !in.u64(hash) || hash != fileHash(dependency)) {
            outcome = Outcome::Stale;
            return std::nullopt;
        }
    }
    UnitResult result;
    if (!readBody(in, result)) {
        outcome = Outcome::Stale;
        return std::nullopt;
    }
    outcome = Outcome::Hit;
    readBytes += bytes.size();
    return result;
}

auto IndexCache::load(const std::string& source, const std::vector<std::string>& arguments) -> std::optional<UnitResult> {
    auto start = std::chrono::steady_clock::now();
    Outcome outcome = Outcome::Missing;
    auto result = readEntry(entryPath(source), source, arguments, outcome);
    // The seed's entry for the same unit holds when every file it read is the same in this tree: its dependencies are checked here.
    if (!result && !seedEntries.empty()) {
        Outcome seeded = Outcome::Missing;
        result = readEntry(seedEntries / entryPath(source).filename(), source, arguments, seeded);
        if (result) {
            seedHitCount++;
            outcome = Outcome::Hit;
        }
    }
    if (!result) {
        if (outcome == Outcome::Stale) {
            staleCount++;
        } else {
            missingCount++;
        }
        return std::nullopt;
    }
    hitCount++;
    result->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return result;
}

auto IndexCache::store(const UnitResult& result, const std::vector<std::string>& arguments) -> void {
    if (!result.parsed || result.errors > 0) {
        return;
    }
    Writer out;
    out.u32(cacheMagic);
    out.u32(cacheVersion);
    out.u64(keyOf(result.source, arguments));
    // The hashes of what was parsed, when the parse gives them; a load compares them with the files as they are then.
    bool parsedHashes = result.dependencyHashes.size() == result.dependencies.size();
    out.u32((uint32_t) result.dependencies.size());
    for (size_t i = 0; i < result.dependencies.size(); i++) {
        out.text(result.dependencies[i]);
        out.u64(parsedHashes ? result.dependencyHashes[i] : fileHash(result.dependencies[i]));
    }
    writeBody(out, result);

    std::error_code error;
    std::filesystem::create_directories(entries, error);
    auto path = entryPath(result.source);
    auto temporary = path;
    temporary += std::format(".{}.tmp", getpid());
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file) {
            return;
        }
        file.write(out.bytes.data(), (std::streamsize) out.bytes.size());
        if (!file) {
            return;
        }
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return;
    }
    writtenBytes += out.bytes.size();
}
