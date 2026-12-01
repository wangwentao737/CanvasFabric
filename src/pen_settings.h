#pragma once

#include "pen_input.h"

namespace canvasfabric {

void showPenSettings(PenInput &input, QWidget *parent, std::function<void()> settingsChanged);

} // namespace canvasfabric
