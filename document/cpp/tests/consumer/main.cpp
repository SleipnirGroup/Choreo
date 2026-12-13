#include <exception>
#include <variant>

#include <wpi/util/json.hpp>

#include "choreo/document/constraints/constraint.hpp"
#include "choreo/document/trajectory.hpp"

#if defined(CHOREO_CONSUMER_APP)
#include "choreo/document/document_store.hpp"
#endif

int main() {
#if !defined(CHOREO_CONSUMER_APP)
  try {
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
  } catch (const std::exception&) {
    return 1;
  }
#endif
  try {
#if defined(CHOREO_CONSUMER_APP)
    choreo::document::DocumentStore store{choreo::document::Document{}};
#else
    wpi::util::json::parse_or_throw("{}").get<choreo::document::Trajectory>();
#endif
  } catch (const std::exception&) {
    return 0;
  }
  return 1;
}