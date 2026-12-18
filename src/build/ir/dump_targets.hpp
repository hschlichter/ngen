// build::ir::dump_targets — print the project's targets for one variant as JSON, for `--dump-targets`.
//
// The IR keeps edges only: a target's name, kind and aliases are gone once it is emitted. This dump is the
// project model before that step, for tools that read the code by its build (ngen-code): every target enabled
// in the variant with its kind, sources, include paths, defines, links and dependencies, every alias with the
// target it selects, every tool and phony target with what it depends on, and each source's compile arguments.
//
// The compile arguments come from the same `VariantEmitter` run that writes the IR (`CompileRecord`), so the dump
// and the build cannot disagree. The arguments leave out what only the build needs: `-MMD -MF <depfile>` and
// `-o <object>`. The source path is the last argument, as in `compile_commands.json`.
//
// Deterministic: targets in `Project::build_all` order, so two runs over the same project print the same bytes.

#pragma once

#include "../framework/alias.hpp"
#include "../framework/cxx/target.hpp"
#include "../framework/inspect.hpp"
#include "../framework/project.hpp"
#include "emit.hpp"
#include "json.hpp"

#include <expected>
#include <map>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace build::ir {

namespace detail {

inline auto write_string_array(std::ostream& out, const std::vector<std::string>& values) -> void {
    out << "[";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i > 0) {
            out << ", ";
        }
        out << "\"" << json_escape(values[i]) << "\"";
    }
    out << "]";
}

inline auto write_path_array(std::ostream& out, const std::vector<Path>& values) -> void {
    std::vector<std::string> strings;
    strings.reserve(values.size());
    for (const auto& value : values) {
        strings.push_back(value.string());
    }
    write_string_array(out, strings);
}

// The compile command without the build's own outputs: no depfile flags, no `-o`.
inline auto analysis_arguments(const Command& command) -> std::vector<std::string> {
    std::vector<std::string> out;
    const auto& argv = command.argv;
    for (std::size_t i = 0; i < argv.size(); ++i) {
        if (argv[i] == "-MMD") {
            continue;
        }
        if (argv[i] == "-MF" || argv[i] == "-o") {
            ++i;
            continue;
        }
        out.push_back(argv[i]);
    }
    return out;
}

} // namespace detail

inline auto dump_targets(const Project& project, std::string_view platform_name, std::string_view config_name, std::ostream& out)
    -> std::expected<void, Error> {
    if (platform_name.empty() || config_name.empty()) {
        return std::unexpected(Error{"--dump-targets requires --platform / -p and --config / -c"});
    }
    auto* platform = project.find_platform(platform_name);
    auto* config = project.find_config(config_name);
    if (!platform || !config) {
        return std::unexpected(Error{"--dump-targets: unknown variant " + std::string(platform_name) + "/" + std::string(config_name)});
    }

    BuildVariant variant{platform, config, Path("_out") / platform->name() / config->name()};
    detail::VariantEmitter emitter(project, variant);
    auto ir = emitter.emit();
    if (!ir) {
        return std::unexpected(ir.error());
    }

    std::map<std::string, std::vector<const detail::CompileRecord*>> records_by_target;
    for (const auto& record : emitter.compile_records()) {
        records_by_target[record.target].push_back(&record);
    }

    out << "{\n";
    out << "  \"format\": 1,\n";
    out << "  \"variant\": \"" << detail::json_escape(ir->variant) << "\",\n";
    out << "  \"project_root\": \"" << detail::json_escape(ir->project_root) << "\",\n";
    out << "  \"targets\": [";

    bool first = true;
    for (auto* target : project.build_all()) {
        if (target->has_extension<cxx::ObjectFile>()) {
            continue;
        }
        auto* alias = target->extension<Alias>();
        auto* cxx_target = target->extension<cxx::Target>();
        if (!target->enabled_for(platform->name(), config->name())) {
            continue;
        }

        out << (first ? "\n" : ",\n");
        first = false;
        out << "    {\n";
        out << "      \"name\": \"" << detail::json_escape(target->name()) << "\",\n";
        out << "      \"kind\": \"" << describe_kind(*target) << "\"";

        if (alias) {
            auto* selected = detail::resolve_alias(target, variant);
            out << ",\n      \"selects\": \"" << detail::json_escape(selected ? selected->name() : std::string()) << "\"\n";
            out << "    }";
            continue;
        }

        std::vector<std::string> depends;
        for (auto* dep : target->deps) {
            if (dep->has_extension<cxx::ObjectFile>()) {
                continue;
            }
            depends.push_back(dep->name());
        }

        // A tool or a phony target: its name, kind and what it depends on.
        if (!cxx_target) {
            out << ",\n      \"depends_on\": ";
            detail::write_string_array(out, depends);
            out << "\n    }";
            continue;
        }

        std::vector<std::string> sources;
        for (const auto& object : cxx_target->objects_data) {
            sources.push_back(object->source().string());
        }
        std::vector<std::string> links;
        for (auto* linked : cxx_target->linked_targets_data) {
            links.push_back(linked->name());
        }
        out << ",\n      \"sources\": ";
        detail::write_string_array(out, sources);
        out << ",\n      \"include\": ";
        detail::write_path_array(out, cxx_target->includes_data);
        out << ",\n      \"public_include\": ";
        detail::write_path_array(out, cxx_target->public_includes_data);
        out << ",\n      \"defines\": ";
        detail::write_string_array(out, cxx_target->defines_data);
        out << ",\n      \"links\": ";
        detail::write_string_array(out, links);
        out << ",\n      \"system_libs\": ";
        detail::write_string_array(out, cxx_target->system_libs_data);
        out << ",\n      \"depends_on\": ";
        detail::write_string_array(out, depends);
        out << ",\n      \"compile\": {";
        bool first_source = true;
        if (auto it = records_by_target.find(target->name()); it != records_by_target.end()) {
            for (const auto* record : it->second) {
                out << (first_source ? "\n" : ",\n");
                first_source = false;
                out << "        \"" << detail::json_escape(record->source.string()) << "\": ";
                detail::write_string_array(out, detail::analysis_arguments(record->command));
            }
        }
        out << (first_source ? "}" : "\n      }");
        out << "\n    }";
    }
    out << "\n  ]\n";
    out << "}\n";
    return {};
}

} // namespace build::ir
