#include "basetree.h"

#include "spawner.h"

#include "log.h"

#include <format>
#include <map>
#include <system_error>

namespace {

auto run(const std::string& command) -> std::expected<std::string, std::string> {
    return runCommandOutput(command);
}

auto trimmed(std::string text) -> std::string {
    while (!text.empty() && (text.back() == '\n' || text.back() == ' ' || text.back() == '\r')) {
        text.pop_back();
    }
    return text;
}

struct TreeEntry {
    std::string type;
    std::string object;
};

// `git ls-tree <revision> external/`: each entry's type (commit for a submodule, tree for a folder) and object, by its name.
auto externalEntries(const std::string& revision) -> std::expected<std::map<std::string, TreeEntry>, std::string> {
    auto output = run(std::format("git ls-tree -z {} external/", shellQuoted(revision)));
    if (!output) {
        return std::unexpected(output.error());
    }
    std::map<std::string, TreeEntry> entries;
    size_t start = 0;
    while (start < output->size()) {
        auto end = output->find('\0', start);
        if (end == std::string::npos) {
            end = output->size();
        }
        std::string line = output->substr(start, end - start);
        start = end + 1;
        // "<mode> <type> <object>\t<path>"
        auto tab = line.find('\t');
        if (tab == std::string::npos) {
            continue;
        }
        auto firstSpace = line.find(' ');
        auto secondSpace = line.find(' ', firstSpace + 1);
        if (firstSpace == std::string::npos || secondSpace == std::string::npos || secondSpace > tab) {
            continue;
        }
        auto path = line.substr(tab + 1);
        auto slash = path.find('/');
        auto name = slash == std::string::npos ? path : path.substr(slash + 1);
        entries[name] = TreeEntry{.type = line.substr(firstSpace + 1, secondSpace - firstSpace - 1), .object = line.substr(secondSpace + 1, tab - secondSpace - 1)};
    }
    return entries;
}

auto isWorktree(const std::filesystem::path& path) -> bool {
    std::error_code error;
    return !std::filesystem::is_symlink(path, error) && std::filesystem::exists(path / ".git", error);
}

// The working directory's external/<name> is a repository of its own (a submodule checked out): without its .git, `git -C` there would
// find the project's repository above it.
auto isSubmoduleRepository(const std::string& name) -> bool {
    std::error_code error;
    return std::filesystem::exists(std::filesystem::path("external") / name / ".git", error);
}

// Makes `path` a symbolic link to the working directory's `external/<name>`, taking away what is there.
auto linkExternal(const std::filesystem::path& path, const std::string& name) -> std::expected<void, std::string> {
    std::error_code error;
    if (isWorktree(path)) {
        auto removed = run(std::format("git -C {} worktree remove --force {}", shellQuoted("external/" + name), shellQuoted(path.string())));
        if (!removed) {
            return std::unexpected(removed.error());
        }
    }
    if (std::filesystem::is_symlink(path, error)) {
        return {};
    }
    std::filesystem::remove_all(path, error);
    auto target = std::filesystem::absolute("external/" + name, error);
    std::filesystem::create_directory_symlink(target, path, error);
    if (error) {
        return std::unexpected(std::format("cannot link {}: {}", path.string(), error.message()));
    }
    return {};
}

} // namespace

auto resolveBase(const std::string& asked) -> std::expected<BaseTree, std::string> {
    BaseTree tree;
    tree.asked = asked;
    std::string revision = asked;
    if (asked == "head" || asked == "HEAD") {
        revision = "HEAD";
        tree.label = "Working tree against HEAD";
    } else if (asked == "last") {
        revision = "HEAD~1";
        tree.label = "The last commit";
    } else if (asked == "branch") {
        auto base = run("git merge-base HEAD main");
        if (!base) {
            return std::unexpected(base.error());
        }
        revision = trimmed(*base);
        tree.label = "This branch against main";
    } else {
        tree.label = asked;
    }
    auto resolved = run(std::format("git rev-parse --verify {}", shellQuoted(revision + "^{commit}")));
    if (!resolved) {
        return std::unexpected(std::format("no commit named '{}'", asked));
    }
    tree.revision = trimmed(*resolved);
    return tree;
}

auto prepareBaseTree(const std::filesystem::path& folder, BaseTree resolved) -> std::expected<BaseTree, std::string> {
    auto tree = std::move(resolved);
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    tree.root = std::filesystem::absolute(folder / "tree", error);
    const auto& root = tree.root;

    if (!isWorktree(root)) {
        // A folder without its worktree (removed by hand, or a run cut short): start again. --force takes the path though git still has it
        // as a worktree that is missing; the repository's other worktrees are left as they are.
        std::filesystem::remove_all(root, error);
        auto added = run(std::format("git worktree add --detach --force {} {}", shellQuoted(root.string()), shellQuoted(tree.revision)));
        if (!added) {
            return std::unexpected(added.error());
        }
        tree.made = true;
    } else {
        // git will not check out over a submodule's path that is a symbolic link: the links go first, and are made again below.
        for (const auto& entry : std::filesystem::directory_iterator(root / "external", error)) {
            if (entry.is_symlink()) {
                std::filesystem::remove(entry.path(), error);
            }
        }
        auto moved = run(std::format("git -C {} checkout --detach --force {}", shellQuoted(root.string()), shellQuoted(tree.revision)));
        if (!moved) {
            return std::unexpected(moved.error());
        }
    }

    auto atBase = externalEntries(tree.revision);
    if (!atBase) {
        return std::unexpected(atBase.error());
    }
    auto atHead = externalEntries("HEAD");
    if (!atHead) {
        return std::unexpected(atHead.error());
    }
    // Every entry of the working directory's external/, and every submodule the base has.
    std::map<std::string, bool> names;
    for (const auto& entry : std::filesystem::directory_iterator("external", error)) {
        if (entry.is_directory()) {
            names[entry.path().filename().string()] = true;
        }
    }
    for (const auto& [name, entry] : *atBase) {
        names[name] = true;
    }
    for (const auto& [name, present] : names) {
        auto path = root / "external" / name;
        auto base = atBase->find(name);
        if (base == atBase->end()) {
            // Tracked at HEAD but not at the base: added since, the base has none. Not tracked at all: the working directory's own.
            if (atHead->contains(name)) {
                continue;
            }
            if (auto linked = linkExternal(path, name); !linked) {
                return std::unexpected(linked.error());
            }
            tree.linked.push_back(name);
            continue;
        }
        if (base->second.type != "commit") {
            continue;
        }
        if (!isSubmoduleRepository(name)) {
            LOG_WARNING("Code", "CodeBaseSubmoduleMissing", name)
                .text(std::format("external/{} isn't checked out as a repository; the base uses the working directory's folder", name));
            if (auto linked = linkExternal(path, name); !linked) {
                return std::unexpected(linked.error());
            }
            tree.missing.push_back(name);
            continue;
        }
        auto headCommit = run(std::format("git -C {} rev-parse HEAD", shellQuoted("external/" + name)));
        if (headCommit && trimmed(*headCommit) == base->second.object) {
            if (auto linked = linkExternal(path, name); !linked) {
                return std::unexpected(linked.error());
            }
            tree.linked.push_back(name);
            continue;
        }
        std::expected<std::string, std::string> checkedOut;
        if (isWorktree(path)) {
            checkedOut = run(std::format("git -C {} checkout --detach --force {}", shellQuoted(path.string()), shellQuoted(base->second.object)));
        } else {
            std::filesystem::remove_all(path, error);
            checkedOut = run(std::format("git -C {} worktree add --detach --force {} {}", shellQuoted("external/" + name), shellQuoted(path.string()), shellQuoted(base->second.object)));
        }
        if (checkedOut) {
            tree.checkedOut.push_back(name);
            continue;
        }
        LOG_WARNING("Code", "CodeBaseSubmoduleMissing", name)
            .text(std::format("external/{} at {} is not in its repository; the base uses the working directory's: {}", name, base->second.object, checkedOut.error()));
        if (auto linked = linkExternal(path, name); !linked) {
            return std::unexpected(linked.error());
        }
        tree.missing.push_back(name);
    }

    LOG_EVENT("Code", "CodeBasePrepared", tree.revision)
        .text(std::format("base {} ({}) {} at {}: external/ {} linked, {} checked out at the base, {} missing",
                          tree.revision.substr(0, 10),
                          tree.label,
                          tree.made ? "checked out" : "moved",
                          root.string(),
                          tree.linked.size(),
                          tree.checkedOut.size(),
                          tree.missing.size()))
        .field("made", tree.made)
        .field("linked", (uint64_t) tree.linked.size())
        .field("checked_out", (uint64_t) tree.checkedOut.size());
    return tree;
}
