// The engine's GL context, counted (v90). Every GL object we make belongs to the context it was made in.
// Quit destroys the engine's context (Window::destroy) but Android keeps the process, so when the game is
// opened again a new engine makes a new context while our statics still hold the old names: in it they
// name nothing, or one of the new engine's objects (names start again from 1). fp_shim.cpp's hook on the
// engine's eglCreateContext counts each one and has every module forget its names - never delete them:
// they are not ours any more - before the new engine compiles anything; each makes its objects again as
// it next draws. (Pausing the app keeps the context: only its surface is dropped.)
#pragma once

namespace glgen {
inline unsigned gGen = 1;  // 1: the first context; the harness's render_run makes its own
}  // namespace glgen
