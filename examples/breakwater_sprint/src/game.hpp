#pragma once

#include <astral/app/app.hpp>

namespace sprint {

class Breakwater : public astral::Game {
public:
    void on_start(astral::Context& ctx) override;
};

void build_presentation(astral::Context& ctx);

} // namespace sprint
