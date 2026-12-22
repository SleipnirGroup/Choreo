// Copyright (c) Choreo contributors

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "choreo/document/codegen.hpp"
#include "choreo/document/document_store.hpp"
#include "document_test_fixture.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;

void Require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string{message});
  }
}

template <typename F>
void Reject(F work, std::string_view message) {
  try {
    work();
  } catch (const std::exception&) {
    return;
  }
  throw std::runtime_error(std::string{message});
}

struct Workspace {
  fs::path root;
  fs::path project;
  fs::path output;

  Workspace() {
    root = fs::temp_directory_path() /
           ("choreo-multilanguage-codegen-" +
            std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(root)) {
      throw std::runtime_error("Cannot create isolated test directory");
    }
    project = root / "deploy";
    output = root / "src" / "main" / "include" / "frc" / "robot";
    fs::create_directories(project);
    fs::create_directories(output);
  }

  ~Workspace() {
    std::error_code error;
    fs::remove_all(root, error);
    if (error) {
      std::cerr << "Cannot clean isolated test directory: " << error.message()
                << '\n';
    }
  }
};

void TestGenericDispatch() {
  Workspace workspace;
  choreo::document::session::DocumentStore store{MakeTestDocument()};
  auto document = *store.Snapshot();
  Require(document.evaluation.variablesValid && document.evaluation.configValid,
          "test document did not evaluate successfully");

  choreo::document::CodeGenConfig config;
  config.root = "../src/main/include/frc/robot";
  config.language = choreo::document::CodeGenLanguage::Cpp;
  config.genVars = true;
  config.genTrajData = true;
  document.project.codegen = config;
  choreo::document::codegen::WriteFiles(workspace.project, document, {});
  Require(fs::exists(workspace.output / "ChoreoVars.hpp") &&
              fs::exists(workspace.output / "ChoreoTraj.hpp"),
          "Generic dispatch did not write the C++ backend outputs");

  {
    std::ofstream file(workspace.output / "choreo_vars.py");
    file << "user content";
  }
  Reject(
      [&] {
        choreo::document::codegen::WriteFiles(workspace.project, document, {});
      },
      "Dispatch must reject a user-owned file from another language");
  Require(fs::exists(workspace.output / "ChoreoVars.hpp"),
          "A rejected dispatch removed the current language output");
  fs::remove(workspace.output / "choreo_vars.py");

  config.language = choreo::document::CodeGenLanguage::Python;
  config.namespaceOverride = "frc.robot";
  config.useChoreoLib = true;
  document.project.codegen = config;
  choreo::document::codegen::WriteFiles(workspace.project, document, {});
  Require(fs::exists(workspace.output / "choreo_vars.py") &&
              !fs::exists(workspace.output / "ChoreoVars.hpp"),
          "Generic dispatch did not switch safely to Python outputs");

  config.language = choreo::document::CodeGenLanguage::Java;
  document.project.codegen = config;
  choreo::document::codegen::WriteFiles(workspace.project, document, {});
  Require(fs::exists(workspace.output / "ChoreoVars.java") &&
              !fs::exists(workspace.output / "choreo_vars.py"),
          "Generic dispatch did not switch safely to Java outputs");

  config.genVars = false;
  document.project.codegen = config;
  choreo::document::codegen::WriteFiles(workspace.project, document, {});
  Require(!fs::exists(workspace.output / "ChoreoVars.java") &&
              fs::exists(workspace.output / "ChoreoTraj.java"),
          "Typed codegen settings did not disable Java variables");

  config.language = choreo::document::CodeGenLanguage::Python;
  config.genVars = true;
  document.project.codegen = config;
  choreo::document::codegen::WriteFiles(workspace.project, document, {});
  Require(fs::exists(workspace.output / "choreo_vars.py") &&
              !fs::exists(workspace.output / "ChoreoVars.java"),
          "Generic dispatch did not recognize and remove Java outputs");
}

void TestUnspecifiedLanguageRejected() {
  choreo::document::Document document;
  document.project.codegen = choreo::document::CodeGenConfig{};
  document.project.codegen->language =
      choreo::document::CodeGenLanguage::Unspecified;
  Reject([&] { choreo::document::codegen::WriteFiles({}, document, {}); },
         "The generic codegen entry point accepted an unspecified language");
}

int main() {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
#endif
  try {
    TestGenericDispatch();
    TestUnspecifiedLanguageRejected();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Multi-language dispatch test failed: " << error.what()
              << '\n';
    return 1;
  }
}
