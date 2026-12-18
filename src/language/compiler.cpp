#include "compiler.hpp"
#include "statement.hpp"
#include "semantic.hpp"
#include "emitter.hpp"

#include <fstream>
#include <random>
#include <tuple>

namespace svm {

using namespace language;

namespace {

class TemporaryDirectory {
public:
    TemporaryDirectory() {
        std::random_device random;
        for (int attempt = 0; attempt < 32; ++attempt) {
            auto candidate = std::filesystem::temp_directory_path() /
                ("svmc-" + std::to_string(random()) + "-" + std::to_string(random()));
            if (std::filesystem::create_directory(candidate)) {
                path_ = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("cannot create temporary compilation directory");
    }

    ~TemporaryDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

std::vector<std::filesystem::path> generate_files(const std::filesystem::path& entry,
                                                  const std::filesystem::path& directory, bool require_main) {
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
    if (require_main) {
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
    }

    using ModuleState = std::tuple<std::size_t, std::size_t, std::size_t>;
    std::vector<std::optional<ModuleState>> generated(pending.size());
    std::vector<std::filesystem::path> compiled;
    for (const auto& name : pending) {
        compiled.push_back(directory / (name + ".svm"));
    }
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
                std::ofstream output(compiled[i], std::ios::binary | std::ios::trunc);
                if (!output) {
                    throw std::runtime_error(compiled[i].string() + ": cannot create compiled module");
                }
                emit_module(output, module, modules, visible, linked);
                output.close();
                if (!output) {
                    throw std::runtime_error(compiled[i].string() + ": cannot write compiled module");
                }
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

}  // namespace

std::vector<std::filesystem::path> compile_source_files(const std::filesystem::path& entry,
                                                       const std::filesystem::path& directory) {
    TemporaryDirectory staging;
    const auto files = generate_files(entry, staging.path(), false);
    std::filesystem::create_directories(directory);
    std::vector<std::filesystem::path> result;
    for (const auto& file : files) {
        const auto destination = directory / file.filename();
        std::filesystem::copy_file(file, destination, std::filesystem::copy_options::overwrite_existing);
        result.push_back(destination);
    }
    return result;
}

Program compile_source_file(const std::filesystem::path& entry,
                            std::span<const char* const> external_modules) {
    TemporaryDirectory staging;
    const auto files = generate_files(entry, staging.path(), true);
    std::vector<std::string> paths;
    paths.reserve(files.size());
    for (const auto& file : files) {
        paths.push_back(file.string());
    }
    std::vector<const char*> arguments;
    arguments.reserve(paths.size() + external_modules.size());
    for (const auto& path : paths) {
        arguments.push_back(path.c_str());
    }
    arguments.insert(arguments.end(), external_modules.begin(), external_modules.end());
    return load_program_files(arguments);
}

int run_source_file(const std::filesystem::path& entry, std::istream& input, std::ostream& output,
                    HeapStatistics* heap_statistics, std::span<const char* const> external_modules) {
    if (heap_statistics) {
        *heap_statistics = {};
    }
    return run(compile_source_file(entry, external_modules), input, output, heap_statistics);
}

}  // namespace svm
