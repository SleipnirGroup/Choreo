// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include "wpi/math/geometry/Translation2d.hpp"
#include "wpi/util/json.hpp"

namespace wpi::math {

/**
 * A collection of translations representing the vertices of a 2D polygon.
 */
class Polygon2d final {
 public:
  Polygon2d() = default;
  explicit Polygon2d(std::vector<Translation2d> vertices)
      : m_vertices{std::move(vertices)} {}

  const std::vector<Translation2d>& vertices() const noexcept {
    return m_vertices;
  }
  std::size_t size() const noexcept { return m_vertices.size(); }
  bool empty() const noexcept { return m_vertices.empty(); }
  Translation2d at(std::size_t index) const { return m_vertices.at(index); }

  /** Returns the nearest vertex to the given point. */
  Translation2d nearest(const Translation2d& point) const {
    if (m_vertices.empty()) {
      throw std::invalid_argument("nearest requires a non-empty polygon");
    }
    return point.Nearest(std::span<const Translation2d>{m_vertices});
  }

 private:
  std::vector<Translation2d> m_vertices;
};

inline void to_json(wpi::util::json& json, const Polygon2d& polygon) {
  json.set_object();
  json["vertices"] = wpi::util::json{polygon.vertices()};
}

inline void from_json(const wpi::util::json& json, Polygon2d& polygon) {
  std::vector<Translation2d> vertices;
  const auto& serialized_vertices = json.at("vertices").get_array();
  vertices.reserve(serialized_vertices.size());
  for (const auto& vertex : serialized_vertices) {
    vertices.push_back(vertex.get<Translation2d>());
  }
  polygon = Polygon2d{std::move(vertices)};
}

}  // namespace wpi::math
