// Copyright (c) Choreo contributors

#pragma once

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <wpi/util/json.hpp>

namespace choreo::document::detail {

inline void CheckProperties(const wpi::util::json& json,
                            std::initializer_list<std::string_view> allowed) {
  for (const auto& [name, value] : json.get_object()) {
    if (std::find(allowed.begin(), allowed.end(), std::string_view{name}) ==
        allowed.end()) {
      throw std::invalid_argument("unexpected JSON property: " +
                                  std::string{name});
    }
  }
}

inline void CheckNumber(const wpi::util::json& json) {
  if (!std::isfinite(json.get_number())) {
    throw std::invalid_argument("geometry value must be finite");
  }
}

inline void CheckPositive(double value) {
  if (!std::isfinite(value) || value <= 0) {
    throw std::invalid_argument("config value must be finite and positive");
  }
}

inline void CheckUuid(std::string_view uuid) {
  if (uuid.size() != 36) {
    throw std::invalid_argument("UUID must use canonical string format");
  }
  for (std::size_t index = 0; index < uuid.size(); ++index) {
    if (index == 8 || index == 13 || index == 18 || index == 23) {
      if (uuid[index] != '-') {
        throw std::invalid_argument("UUID must use canonical string format");
      }
    } else {
      const auto character = uuid[index];
      const bool isHex = (character >= '0' && character <= '9') ||
                         (character >= 'a' && character <= 'f') ||
                         (character >= 'A' && character <= 'F');
      if (!isHex) {
        throw std::invalid_argument("UUID must use canonical string format");
      }
    }
  }
}

inline void CheckTranslation(const wpi::util::json& json) {
  CheckProperties(json, {"x", "y"});
  CheckNumber(json.at("x"));
  CheckNumber(json.at("y"));
}

inline void CheckRotation(const wpi::util::json& json) {
  CheckProperties(json, {"radians"});
  CheckNumber(json.at("radians"));
}

inline void CheckPose(const wpi::util::json& json) {
  CheckProperties(json, {"translation", "rotation"});
  CheckTranslation(json.at("translation"));
  CheckRotation(json.at("rotation"));
}

inline void CheckPolygon(const wpi::util::json& json) {
  CheckProperties(json, {"vertices"});
  const auto& vertices = json.at("vertices").get_array();
  for (const auto& vertex : vertices) {
    CheckTranslation(vertex);
  }
}

inline void CheckDistinctPolygon(const wpi::util::json& json) {
  CheckPolygon(json);
  const auto& vertices = json.at("vertices").get_array();
  if (vertices.size() < 3) {
    throw std::invalid_argument(
        "config polygon requires at least three vertices");
  }
  std::vector<std::pair<double, double>> points;
  for (const auto& vertex : vertices) {
    const auto point =
        std::pair{vertex.at("x").get_number(), vertex.at("y").get_number()};
    if (std::find(points.begin(), points.end(), point) != points.end()) {
      throw std::invalid_argument("config polygon has a duplicate vertex");
    }
    points.push_back(point);
  }
}

inline void CheckConvexPolygon(const wpi::util::json& json) {
  CheckDistinctPolygon(json);
  std::vector<std::pair<double, double>> points;
  for (const auto& vertex : json.at("vertices").get_array()) {
    points.emplace_back(vertex.at("x").get_number(),
                        vertex.at("y").get_number());
  }
  double signedArea = 0;
  int winding = 0;
  for (std::size_t index = 0; index < points.size(); ++index) {
    const auto [startX, startY] = points[index];
    const auto [endX, endY] = points[(index + 1) % points.size()];
    signedArea += startX * endY - startY * endX;
    for (const auto& [pointX, pointY] : points) {
      const auto cross = (endX - startX) * (pointY - startY) -
                         (endY - startY) * (pointX - startX);
      if (!std::isfinite(cross)) {
        throw std::invalid_argument("polygon cross product must be finite");
      }
      if (cross != 0) {
        const int direction = cross > 0 ? 1 : -1;
        if (winding != 0 && direction != winding) {
          throw std::invalid_argument("bumper polygon must be convex");
        }
        winding = direction;
      }
    }
  }
  if (!std::isfinite(signedArea) || signedArea == 0) {
    throw std::invalid_argument("bumper polygon must have nonzero area");
  }
}

inline void CheckRectangle(const wpi::util::json& json) {
  CheckProperties(json, {"center", "xWidth", "yWidth"});
  CheckPose(json.at("center"));
  CheckNumber(json.at("xWidth"));
  CheckNumber(json.at("yWidth"));
}

inline void CheckEllipse(const wpi::util::json& json) {
  CheckProperties(json, {"center", "xSemiAxis", "ySemiAxis"});
  CheckPose(json.at("center"));
  CheckNumber(json.at("xSemiAxis"));
  CheckNumber(json.at("ySemiAxis"));
  if (json.at("xSemiAxis").get_number() <= 0 ||
      json.at("ySemiAxis").get_number() <= 0) {
    throw std::invalid_argument("ellipse semi-axes must be positive");
  }
}

}  // namespace choreo::document::detail
