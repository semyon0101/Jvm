#include "compiler.hpp"
#include "statement.hpp"
#include "semantic.hpp"
#include "emitter.hpp"

#include <tuple>

namespace svm {

using namespace language;

std::vector<bytecode::Module> compile_source_modules(const std::filesystem::path& entry) {
    auto first = read_module(entry);
    const auto entry_name = first.name;
    Modules modules;
    modules.emplace(entry_name, std::move(first));
    std::vector<std::string> pending{entry_name};
    for (std::size_t index = 0; index < pending.size(); ++index) {
        const auto& module = modules.at(pending[index]);
        for (const auto& [name, token] : module.imports) {
            if (modules.contains(name)) {
                continue;
            }
            const auto dependency = entry.parent_path() / (name + ".sl");
            if (!std::filesystem::exists(dependency)) {
                Parser(module).error(token, "module source not found: '" + dependency.string() + "'");
            }
            modules.emplace(name, read_module(dependency));
            pending.push_back(name);
        }
    }
    parse_bodies(modules);
    validate(modules);
    const auto& entry_module = modules.at(entry_name);
    const auto entry_function = entry_module.functions.find("main");
    if (entry_function == entry_module.functions.end()) {
        Parser(entry_module).error(entry_module.tokens.front(), "entry module must define fn main()");
    }
    if (!entry_function->second.parameters.empty()) {
        Parser(entry_module).error(entry_function->second.name, "main must take no arguments");
    }
    const auto& return_type = entry_function->second.result;
    if (!return_type.empty() && return_type != "int") {
        Parser(entry_module).error(entry_function->second.name, "main must return an integer exit code");
    }

    using ModuleState = std::tuple<std::size_t, std::size_t, std::size_t>;
    std::vector<std::optional<ModuleState>> generated(pending.size());
    std::vector<bytecode::Module> compiled(pending.size());
    // A specialization can add a class or expose an implementation in another module.
    // These sets only grow, so a module needs regeneration when its own state changes.
    for (;;) {
        const auto linked = linked_types(modules);
        const auto visible = exported_implementations(modules, linked);
        bool changed = false;
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const auto& module = modules.at(pending[i]);
            std::size_t linked_count = 0;
            std::size_t visible_count = 0;
            for (const auto& [name, type] : module.classes) {
                linked_count += linked.contains(&type);
                visible_count += visible.contains(&type);
            }
            const ModuleState state{module.classes.size(), linked_count, visible_count};
            if (generated[i] != state) {
                compiled[i] = emit_module(module, modules, visible, linked);
                generated[i] = state;
                changed = true;
            }
        }
        if (!changed) {
            break;
        }
    }
    return compiled;
}

Program compile_source_file(const std::filesystem::path& entry) {
    return link_program(compile_source_modules(entry));
}

int run_source_file(const std::filesystem::path& entry, std::istream& input, std::ostream& output,
                    HeapStatistics* heap_statistics) {
    if (heap_statistics) {
        *heap_statistics = {};
    }
    return run(compile_source_file(entry), input, output, heap_statistics);
}

}  // namespace svm
