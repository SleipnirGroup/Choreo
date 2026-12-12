#include "choreo/document/codegen_config.hpp"

#include <filesystem>
#include <stdexcept>

#include "choreo/document/json_validation.hpp"

namespace choreo::document {

wpi::util::json CodeGenConfig::ToJson() const {
  const std::filesystem::path path{root};
  if (root.empty() || path.is_absolute() || path.has_root_name() ||
      (language != "Java" && language != "C++" && language != "Python") ||
      (namespaceOverride && namespaceOverride->empty())) {
    throw std::invalid_argument("invalid code generation settings");
  }
  auto json =
      wpi::util::json::object("root", root, "language", language, "genVars",
                              genVars, "genTrajData", genTrajData);
  if (namespaceOverride) {
    json["namespace"] = *namespaceOverride;
  }
  if (useChoreoLib) {
    json["useChoreoLib"] = *useChoreoLib;
  }
  return json;
}

CodeGenConfig CodeGenConfig::FromJson(const wpi::util::json& json) {
  detail::CheckProperties(json, {"root", "language", "namespace", "genVars",
                                 "genTrajData", "useChoreoLib"});
  CodeGenConfig result;
  result.root = json.at("root").get_string();
  result.language = json.at("language").get_string();
  result.genVars = json.at("genVars").get_bool();
  result.genTrajData = json.at("genTrajData").get_bool();
  if (json.contains("namespace")) {
    result.namespaceOverride = json.at("namespace").get_string();
  }
  if (json.contains("useChoreoLib")) {
    result.useChoreoLib = json.at("useChoreoLib").get_bool();
  }
  result.ToJson();
  return result;
}

void to_json(wpi::util::json& json, const CodeGenConfig& value) {
  json = value.ToJson();
}

void from_json(const wpi::util::json& json, CodeGenConfig& value) {
  value = CodeGenConfig::FromJson(json);
}

}  // namespace choreo::document
