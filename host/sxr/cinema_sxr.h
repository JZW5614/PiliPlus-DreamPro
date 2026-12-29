// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <GLES3/gl3.h>
#include <jni.h>

namespace cinema_sxr {
bool submit(const GLuint textures[2], int width, int height, const float head[4], const float projection[8],
            bool room, bool srgbTexture);
bool failed();
bool hasPresented();
bool cameraFailed();
bool cameraShowing();
void stop();
void release(JNIEnv* env);
}
