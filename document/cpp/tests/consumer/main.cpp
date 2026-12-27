// Copyright (c) Choreo contributors

#include <exception>
#include <iostream>
#include <variant>

#include <wpi/util/json.hpp>

#include "choreo/document/constraints/constraint.hpp"
#include "choreo/document/constraints/point_at.hpp"
#include "choreo/document/constraints/stop_point.hpp"
#include "choreo/document/trajectory.hpp"

#if defined(CHOREO_CONSUMER_APP)
#include "choreo/document/document_store.hpp"
#include "choreo/document/evaluation.hpp"
#endif

int main() {
#if !defined(CHOREO_CONSUMER_APP)
  try {
    const auto point = wpi::util::json::parse_or_throw(R"({
      "type":"PointAt","target":{"exp":"target","val":null},
      "tolerance":{"exp":"1 rad","val":1},
      "heading":{"exp":"heading","val":null}
    })");
    const auto serialized =
        wpi::util::json{point.get<choreo::document::constraints::PointAt>()};
    if (wpi::util::json::parse_or_throw(serialized.to_string()) !=
        wpi::util::json::parse_or_throw(point.to_string())) {
      std::cerr << "PointAt did not round-trip\n";
      return 1;
    }
    const auto constraint =
        wpi::util::json::parse_or_throw(R"({
      "uuid":"00000000-0000-4000-8000-000000000001",
      "from":"first","data":{"type":"StopPoint"},"enabled":true
    })")
            .get<choreo::document::constraints::Constraint>();
    if (!std::holds_alternative<choreo::document::constraints::StopPoint>(
            constraint.data)) {
      return 1;
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
#endif
  try {
#if defined(CHOREO_CONSUMER_APP)
    const auto materialized = choreo::document::evaluation::MaterializeContent(
        choreo::document::Document{});
    if (materialized.project.config) {
      return 1;
    }
    choreo::document::session::DocumentStore store{
        choreo::document::Document{}};
#else
    wpi::util::json::parse_or_throw("{}").get<choreo::document::Trajectory>();
#endif
  } catch (const std::exception&) {
    return 0;
  }
  return 1;
}
