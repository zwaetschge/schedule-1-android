#ifdef __ANDROID__
#include <jni.h>
#include <android/log.h>
#include "s1_repack.h"
#include <string>

#define S1_LOG(...) __android_log_print(ANDROID_LOG_INFO, "ScheduleI-Repack", __VA_ARGS__)

struct JniProgressCtx {
    JNIEnv *env;
    jobject cb_obj;
    jmethodID on_progress;
};

static void jni_progress_cb(int phase, int done, int total, const char *detail, void *user) {
    auto *ctx = static_cast<JniProgressCtx *>(user);
    if (!ctx || !ctx->env || !ctx->cb_obj || !ctx->on_progress) return;
    jstring jdet = ctx->env->NewStringUTF(detail ? detail : "");
    ctx->env->CallVoidMethod(ctx->cb_obj, ctx->on_progress, (jint)phase, (jint)done, (jint)total, jdet);
    if (jdet) ctx->env->DeleteLocalRef(jdet);
    if (ctx->env->ExceptionCheck()) ctx->env->ExceptionClear();
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_schedule1_recomp_Schedule1Repacker_nativeConvertSteamDir(
    JNIEnv *env, jclass,
    jstring jSrcDir, jstring jOutObb, jstring jOutRuntimeDir, jobject jCallback) {

    const char *src = jSrcDir ? env->GetStringUTFChars(jSrcDir, nullptr) : nullptr;
    const char *obb = jOutObb ? env->GetStringUTFChars(jOutObb, nullptr) : nullptr;
    const char *rt  = jOutRuntimeDir ? env->GetStringUTFChars(jOutRuntimeDir, nullptr) : nullptr;

    JniProgressCtx ctx{env, jCallback, nullptr};
    if (jCallback) {
        jclass cls = env->GetObjectClass(jCallback);
        if (cls) {
            ctx.on_progress = env->GetMethodID(cls, "onProgress", "(IIILjava/lang/String;)V");
            env->DeleteLocalRef(cls);
        }
    }

    S1_LOG("Starting on-device Steam->Vulkan OBB conversion: src=%s -> obb=%s",
           src ? src : "(null)", obb ? obb : "(null)");
    char err[512] = {};
    int rc = s1_repack_convert_steam_dir(
        src, obb, rt,
        ctx.on_progress ? jni_progress_cb : nullptr,
        &ctx,
        err, sizeof(err));

    if (src) env->ReleaseStringUTFChars(jSrcDir, src);
    if (obb) env->ReleaseStringUTFChars(jOutObb, obb);
    if (rt)  env->ReleaseStringUTFChars(jOutRuntimeDir, rt);

    if (rc == 0) {
        S1_LOG("On-device Steam->Vulkan OBB conversion SUCCEEDED");
        return nullptr; // null means success
    }
    S1_LOG("On-device Steam->Vulkan OBB conversion FAILED: %s", err);
    return env->NewStringUTF(err[0] ? err : "Conversion failed");
}
#endif
