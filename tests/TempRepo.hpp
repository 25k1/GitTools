#pragma once

#include "git/Git.hpp"
#include "util/System.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace git_tools {

class TempRepo {
public:
    explicit TempRepo(const char* name = "gittools-tests-repo")
        : path_(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
        Git({L"init", L"-q", L"-b", L"main"});
        Git({L"config", L"user.name", L"Test User"});
        Git({L"config", L"user.email", L"test@example.com"});
        Git({L"config", L"commit.gpgsign", L"false"});
        Git({L"config", L"core.autocrlf", L"false"});
    }

    ~TempRepo() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    TempRepo(const TempRepo&)            = delete;
    TempRepo& operator=(const TempRepo&) = delete;

    std::wstring Path() const { return path_.wstring(); }

    void Git(std::vector<std::wstring> args) const {
        REQUIRE(RunGit(Concat({L"-c", L"user.name=Test User", L"-c",
                               L"user.email=test@example.com"},
                              args),
                       Path())
                    .ok());
    }

    void Write(const std::string& name, const std::string& text) const {
        std::ofstream(path_ / name, std::ios::binary) << text;
    }

    std::string Read(const std::string& name) const {
        std::ifstream in(path_ / name, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }

    std::wstring Output(std::vector<std::wstring> args) const {
        return GitOutput(args, Path());
    }

    void Commit(const std::wstring& subject) const {
        Git({L"commit", L"-q", L"--allow-empty", L"-m", subject});
    }

private:
    std::filesystem::path path_;
};

}
