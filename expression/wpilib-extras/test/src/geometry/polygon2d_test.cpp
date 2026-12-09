// Copyright (c) Choreo contributors

#include "wpi/math/geometry/polygon2d.hpp"

#include <stdexcept>
#include <vector>

#include <wpi/util/json.hpp>

int main() {
  using wpi::math::Polygon2d;
  using wpi::math::Translation2d;
  using wpi::units::meter_t;

  Polygon2d polygon{std::vector<Translation2d>{
      Translation2d{meter_t{0.0}, meter_t{0.0}},
      Translation2d{meter_t{3.0}, meter_t{0.0}},
      Translation2d{meter_t{0.0}, meter_t{3.0}},
  }};
  if (polygon.size() != 3 || polygon.empty() ||
      polygon.at(1) != Translation2d{meter_t{3.0}, meter_t{0.0}} ||
      polygon.nearest(Translation2d{meter_t{2.8}, meter_t{0.2}}) !=
          Translation2d{meter_t{3.0}, meter_t{0.0}}) {
    return 1;
  }
  wpi::util::json serialized = polygon;
  if (!serialized.is_object() ||
      serialized.at("vertices").get_array().size() != polygon.size() ||
      serialized.get<Polygon2d>().vertices() != polygon.vertices()) {
    return 1;
  }
  try {
    Polygon2d{}.nearest(Translation2d{});
  } catch (const std::invalid_argument&) {
    return 0;
  }
  return 1;
}
