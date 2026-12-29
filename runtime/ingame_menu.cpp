/* In-Game Quick Menu JNI bridge: live runtime settings, gamepad Select+Start
 * callback, Quicksave (F5) / Quickload (F9) / Console (~), and clean exit flush. */
#include <SDL2/SDL.h>
#include <cstdio>
#include <mutex>

extern "C" {
#include "rt.h"
void input_set_menu_open(int open);
void input_set_nintendo(int on);
void input_set_combos(int on);
void input_set_controller_opts(int deadzone_pct, int invert_y, int rumble_on);
void lockon_set_enabled(int on);
void touch_set_menu_open(int open);
void touch_set_fps_overlay(int mode, int corner);
void touch_set_controls(int touch_on, int auto_hide);
void touch_get_perf(float *fps, float *ms);
void platform_inject_key(int sdl_scancode, int frames);
int platform_text_input(int toggle);
void xaudio2_set_suspended(int suspended);
void xaudio2_set_muted(int muted);
#ifdef __ANDROID__
void d3d9_set_target_fps(int fps);
#endif
}

#ifdef __ANDROID__
#include <dlfcn.h>
#include <jni.h>

namespace {
std::mutex g_jni_lock;
JavaVM *g_vm = nullptr;
jobject g_activity_ref = nullptr;
jmethodID g_toggle_mid = nullptr;
}

extern "C" void ingame_notify_toggle_menu(void) {
    JavaVM *vm = nullptr;
    jobject act = nullptr;
    jmethodID mid = nullptr;
    {
        std::lock_guard<std::mutex> l(g_jni_lock);
        vm = g_vm;
        act = g_activity_ref;
        mid = g_toggle_mid;
    }
    if (!vm || !act || !mid) return;
    JNIEnv *env = nullptr;
    bool attached = false;
    jint st = vm->GetEnv((void **)&env, JNI_VERSION_1_6);
    if (st == JNI_EDETACHED) {
        if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
        attached = true;
    } else if (st != JNI_OK || !env) {
        return;
    }
    env->CallVoidMethod(act, mid);
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (attached) vm->DetachCurrentThread();
}

extern "C" JNIEXPORT void JNICALL
Java_com_tj_skyrim_SkyrimActivity_nativeBindActivity(JNIEnv *env, jobject thiz) {
    std::lock_guard<std::mutex> l(g_jni_lock);
    env->GetJavaVM(&g_vm);
    if (g_activity_ref) {
        env->DeleteGlobalRef(g_activity_ref);
        g_activity_ref = nullptr;
    }
    g_activity_ref = env->NewGlobalRef(thiz);
    jclass cls = env->GetObjectClass(thiz);
    g_toggle_mid = env->GetMethodID(cls, "onNativeToggleMenu", "()V");
    env->DeleteLocalRef(cls);
}

extern "C" JNIEXPORT void JNICALL
Java_com_tj_skyrim_SkyrimActivity_nativeUnbindActivity(JNIEnv *env, jobject) {
    std::lock_guard<std::mutex> l(g_jni_lock);
    if (g_activity_ref) {
        env->DeleteGlobalRef(g_activity_ref);
        g_activity_ref = nullptr;
    }
    g_toggle_mid = nullptr;
}

extern "C" JNIEXPORT void JNICALL
Java_com_tj_skyrim_SkyrimActivity_nativeSetMenuOpen(JNIEnv *, jclass, jboolean open) {
    int on = open ? 1 : 0;
    input_set_menu_open(on);
    touch_set_menu_open(on);
}

extern "C" JNIEXPORT void JNICALL
Java_com_tj_skyrim_SkyrimActivity_nativeApplyLiveSettings(
        JNIEnv *, jclass,
        jint fpsLimit, jint fpsMode, jint fpsCorner,
        jboolean sgsr, jboolean muted,
        jboolean touchOn, jboolean autoHideTouch,
        jboolean nintendo, jint deadzonePct,
        jboolean invertY, jboolean rumble, jboolean combos, jboolean lockOn) {
    using PfnInt = void (*)(int);
    static PfnInt pSetFps  = (PfnInt)dlsym(RTLD_DEFAULT, "dxvk_set_target_fps");
    static PfnInt pSetSgsr = (PfnInt)dlsym(RTLD_DEFAULT, "dxvk_set_sgsr");
    if (pSetFps) pSetFps((int)fpsLimit);
    if (pSetSgsr) pSetSgsr(sgsr ? 1 : 0);
    d3d9_set_target_fps((int)fpsLimit);
    touch_set_fps_overlay((int)fpsMode, (int)fpsCorner);
    touch_set_controls(touchOn ? 1 : 0, autoHideTouch ? 1 : 0);
    xaudio2_set_muted(muted ? 1 : 0);
    input_set_nintendo(nintendo ? 1 : 0);
    input_set_controller_opts((int)deadzonePct, invertY ? 1 : 0, rumble ? 1 : 0);
    input_set_combos(combos ? 1 : 0);
    lockon_set_enabled(lockOn ? 1 : 0);
    LOG("ingame: applied live settings (fps=%d hud=%d/%d sgsr=%d mute=%d touch=%d/%d nint=%d dz=%d invY=%d rumb=%d comb=%d lock=%d)",
        (int)fpsLimit, (int)fpsMode, (int)fpsCorner, sgsr ? 1 : 0, muted ? 1 : 0,
        touchOn ? 1 : 0, autoHideTouch ? 1 : 0, nintendo ? 1 : 0, (int)deadzonePct,
        invertY ? 1 : 0, rumble ? 1 : 0, combos ? 1 : 0, lockOn ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL
Java_com_tj_skyrim_SkyrimActivity_nativeTriggerQuickSave(JNIEnv *, jclass) {
    platform_inject_key(SDL_SCANCODE_F5, 6);
    LOG("ingame: injected Quicksave (F5)");
}

extern "C" JNIEXPORT void JNICALL
Java_com_tj_skyrim_SkyrimActivity_nativeTriggerQuickLoad(JNIEnv *, jclass) {
    platform_inject_key(SDL_SCANCODE_F9, 6);
    LOG("ingame: injected Quickload (F9)");
}

extern "C" JNIEXPORT void JNICALL
Java_com_tj_skyrim_SkyrimActivity_nativeToggleConsole(JNIEnv *, jclass) {
    platform_inject_key(SDL_SCANCODE_GRAVE, 4);
    platform_text_input(1);
    LOG("ingame: injected Console (~) + keyboard");
}

extern "C" JNIEXPORT void JNICALL
Java_com_tj_skyrim_SkyrimActivity_nativePrepareExit(JNIEnv *, jclass) {
    xaudio2_set_muted(1);
    xaudio2_set_suspended(1);
    void (*save_cache)(void) = (void (*)(void))dlsym(RTLD_DEFAULT, "dxvk_save_pipeline_cache");
    if (save_cache) save_cache();
    fflush(NULL);
    LOG("ingame: exit flushed (audio suspended + VkPipelineCache saved)");
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_tj_skyrim_SkyrimActivity_nativeGetPerfStats(JNIEnv *env, jclass) {
    float fps = 0.0f, ms = 0.0f;
    touch_get_perf(&fps, &ms);
    jfloatArray arr = env->NewFloatArray(2);
    if (arr) {
        jfloat buf[2] = {fps, ms};
        env->SetFloatArrayRegion(arr, 0, 2, buf);
    }
    return arr;
}
#else
extern "C" void ingame_notify_toggle_menu(void) {}
#endif
