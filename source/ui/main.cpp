// SPDX-License-Identifier: GPL-3.0-or-later
#include "../console/session.hpp"
#include "even.hpp"
#include "main_frame.hpp"
#include "screen.hpp"
#include "touch.hpp"

int main()
{
    if (!brls::Application::init(APP_TITLE))
        return EXIT_FAILURE;
    screen::fill();
    yadt::ui::keepScrollBars();
    brls::i18n::loadTranslations();
    yadt::console::startServices();
    brls::Application::pushView(new yadt::ui::MainFrame());
    while (brls::Application::mainLoop()) {
        yadt::ui::runLater();
        yadt::ui::handleTouch();
    }
    yadt::console::stopServices();
    return EXIT_SUCCESS;
}
