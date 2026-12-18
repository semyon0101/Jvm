#include "compiler.hpp"
#include "statement.hpp"
#include "semantic.hpp"
#include "emitter.hpp"
#include "external_api.hpp"
#include "module.hpp"

#include <fstream>
#include <random>

namespace svm {

using namespace language;

namespace {

class TemporaryDirectory {
public:
    explicit TemporaryDirectory(const std::filesystem::path& parent = std::filesystem::temp_directory_path()) {
        std::random_device random;
        for (int attempt = 0; attempt < 32; ++attempt) {
            auto candidate = parent /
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
        if (!preserved_) std::filesystem::remove_all(path_, error);
    }

    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    const std::filesystem::path& path() const { return path_; }
    void preserve() { preserved_ = true; }

private:
    std::filesystem::path path_;
    bool preserved_ = false;
};

std::vector<std::filesystem::path> generate_files(const std::filesystem::path& entry,
                                                  const std::filesystem::path& directory, bool require_main,
                                                  std::span<const char* const> external_modules) {
    auto first = read_module(entry);
    const auto entry_name = first.name;
    Modules modules;
    modules.emplace(entry_name, std::move(first));
    for (const auto* path : external_modules) {
        auto module = read_external_api(path);
        const auto name = module.name;
        if (!modules.emplace(name, std::move(module)).second) {
            throw std::runtime_error(std::string(path) + ": duplicate module '" + name + "'");
        }
    }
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
    validate_external_api(modules, false);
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
        if (!return_type.is_any() && return_type != "int") {
            Parser(entry_module).error(entry_function->second.name, "main must return an integer exit code");
        }
    }

    std::vector<std::optional<std::size_t>> generated(pending.size());
    std::vector<detail::LoweredModule> lowered(pending.size());
    // Lowering can discover new generic specializations in any source module.
    // The class sets grow monotonically, so only changed modules are lowered again.
    for (;;) {
        bool changed = false;
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const auto& module = modules.at(pending[i]);
            const auto state = module.classes.size();
            if (generated[i] != state) {
                lowered[i] = lower_module(module, modules);
                generated[i] = state;
                changed = true;
            }
        }
        if (!changed) break;
    }
    validate_external_api(modules, true);
    const auto linked = linked_types(modules);
    const auto visible = exported_implementations(modules, linked);
    std::vector<std::filesystem::path> compiled;
    for (std::size_t i = 0; i < pending.size(); ++i) {
        const auto& module = modules.at(pending[i]);
        const auto path = directory / (pending[i] + ".svm");
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (!output) throw std::runtime_error(path.string() + ": cannot create compiled module");
        emit_module(output, module, modules, lowered[i], visible, linked);
        output.close();
        if (!output) throw std::runtime_error(path.string() + ": cannot write compiled module");
        compiled.push_back(path);
    }
    // Compile-only mode still verifies the actual serialized modules. Imports
    // may remain unresolved until the caller supplies the other modules.
    for (const auto& file : compiled) {
        std::ifstream input(file);
        if (!input) throw std::runtime_error(file.string() + ": cannot reopen compiled module");
        auto module = bytecode::read_module({file.string(), input});
        bytecode::validate_module(module);
    }
    return compiled;
}

}  // namespace

std::vector<std::filesystem::path> compile_source_files(const std::filesystem::path& entry,
                                                       const std::filesystem::path& directory, std::span<const char* const> external_modules) {
    TemporaryDirectory staging;
    const auto files = generate_files(entry, staging.path(), false, external_modules);
    std::filesystem::create_directories(directory);
    TemporaryDirectory transaction(directory);
    struct Output {
        std::filesystem::path destination;
        std::filesystem::path staged;
        std::filesystem::path backup;
        bool backed_up = false;
        bool installed = false;
    };
    std::vector<Output> outputs;
    std::vector<std::filesystem::path> result;
    for (const auto& file : files) {
        const auto destination = directory / file.filename();
        const auto status = std::filesystem::symlink_status(destination);
        if (std::filesystem::exists(status) && !std::filesystem::is_regular_file(status)) {
            throw std::runtime_error(destination.string() + ": output must be a regular file");
        }
        const auto staged = transaction.path() / file.filename();
        const auto backup = transaction.path() / (file.filename().string() + ".previous");
        std::filesystem::copy_file(file, staged);
        outputs.push_back({destination, staged, backup});
        result.push_back(destination);
    }
    try {
        for (auto& output : outputs) {
            if (std::filesystem::exists(output.destination)) {
                std::filesystem::rename(output.destination, output.backup);
                output.backed_up = true;
            }
            std::filesystem::rename(output.staged, output.destination);
            output.installed = true;
        }
    } catch (...) {
        bool rollback_failed = false;
        for (auto it = outputs.rbegin(); it != outputs.rend(); ++it) {
            std::error_code error;
            if (it->installed) {
                std::filesystem::remove(it->destination, error);
                rollback_failed = rollback_failed || bool(error);
            }
            if (it->backed_up) {
                std::filesystem::rename(it->backup, it->destination, error);
                rollback_failed = rollback_failed || bool(error);
            }
        }
        if (rollback_failed) {
            transaction.preserve();
            throw std::runtime_error("output rollback failed; recover previous files from " + transaction.path().string());
        }
        throw;
    }
    return result;
}

Program compile_source_file(const std::filesystem::path& entry,
                            std::span<const char* const> external_modules) {
    TemporaryDirectory staging;
    const auto files = generate_files(entry, staging.path(), true, external_modules);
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
