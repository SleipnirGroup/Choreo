#include <exception>

#include <wpi/util/json.hpp>

#include "choreo/document/trajectory.hpp"

#if defined(CHOREO_CONSUMER_APP)
#include "choreo/document/document_store.hpp"
#endif

int main() {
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