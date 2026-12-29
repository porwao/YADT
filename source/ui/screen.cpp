// SPDX-License-Identifier: GPL-3.0-or-later
#include "screen.hpp"

#include <borealis.hpp>
#include <switch.h>

namespace screen {

static GLFWframebuffersizefun resizeBorealis = nullptr;

/// Passes on the window's own size in place of the part that GLFW reports.
static void onResize(GLFWwindow* window, int width, int height)
{
    u32 fullWidth = 0, fullHeight = 0;
    if (R_SUCCEEDED(nwindowGetDimensions(nwindowGetDefault(), &fullWidth, &fullHeight)) && fullWidth && fullHeight)
    {
        width  = fullWidth;
        height = fullHeight;
    }
    resizeBorealis(window, width, height);
}

void fill()
{
    GLFWwindow* window = glfwGetCurrentContext();
    if (!window || resizeBorealis)
        return;
    resizeBorealis = glfwSetFramebufferSizeCallback(window, onResize);
    if (!resizeBorealis)
    {
        glfwSetFramebufferSizeCallback(window, nullptr);
        return;
    }
    int width = 0, height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    onResize(window, width, height);
}

} // namespace screen
