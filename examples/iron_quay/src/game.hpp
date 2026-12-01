#pragma once

#include <astral/app/app.hpp>

namespace quay {

class IronQuay : public astral::Game {
public:
    void on_start(astral::Context& ctx) override;
};

void build_yard(astral::Context& ctx);
void build_presentation(astral::Context& ctx);

} // namespace quay
