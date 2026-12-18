#pragma once
#include "xbe.hpp"
#include "kernel/nv2a_graphics.hpp"

namespace xbe::live {
bool bind_input(const ParseResult& image);
void present(const kernel::Nv2aFrame& frame);
}
