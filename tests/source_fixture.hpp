#pragma once

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace svm::test {

class Sources {
public:
    Sources()
        : root_(std::filesystem::temp_directory_path() /
                ("svmc-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
        REQUIRE(std::filesystem::create_directory(root_));
    }

    ~Sources() {
        std::error_code error;
        std::filesystem::remove_all(root_, error);
    }

    std::filesystem::path write(std::string_view name, std::string_view source) const {
        auto path = root_ / name;
        std::ofstream file(path);
        REQUIRE(file << source << std::flush);
        return path;
    }

private:
    std::filesystem::path root_;
};

}  // namespace svm::test
