// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <wpi/util/json.hpp>

namespace choreo::document::codegen::detail {

using Json = wpi::util::json;

struct TrajectoryMetadata {
  std::string name;
  std::optional<std::size_t> segment;
  double duration;
  Json initialPose;
  Json endPose;
};

struct NamespaceNode {
  std::map<std::string, Json> definitions;
  std::map<std::string, NamespaceNode> children;
};

std::string Number(double value);
bool ValidIdentifier(std::string_view value);
void RequireIdentifier(std::string_view value);
NamespaceNode GetVariableNamespaces(const Json& project);
std::vector<TrajectoryMetadata> GetTrajectoryMetadata(const Json& trajectories);

}  // namespace choreo::document::codegen::detail
