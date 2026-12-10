#pragma once

#include "capture/capture.hpp"

std::unique_ptr<Capture> make_x11_capture();
