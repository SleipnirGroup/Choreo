// Copyright (c) Choreo contributors

#include <catch2/catch_session.hpp>
#include <wpi/hal/HAL.h>

#include "choreo/Choreo.hpp"

int main(int argc, char** argv) {
  if (!HAL_Initialize()) {
    return 1;
  }
  Catch::Session session;
  int result = session.run(argc, argv);
  HAL_Shutdown();
  return result;
}
