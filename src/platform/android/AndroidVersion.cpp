// Game version detection: PackageManager.getPackageInfo(<pkg>).versionName,
// where <pkg> is taken from the path of libminecraftpe.so when it is already
// mapped (/data/app/~~x/<pkg>-y/lib/arm64/libminecraftpe.so) and defaults to
// com.mojang.minecraftpe.

#include <jni.h>

#include <string>

#include "common/Backend.hpp"
#include "core/Log.hpp"
#include "platform/android/AndroidInternal.hpp"

namespace core::android {
namespace {

std::string packageFromPath(const std::string& path) {
    const auto lib = path.rfind("/lib/");
    if (lib == std::string::npos) return {};
    const auto start = path.rfind('/', lib - 1);
    if (start == std::string::npos) return {};
    std::string dir = path.substr(start + 1, lib - start - 1);  // <pkg>-<random>
    const auto dash = dir.rfind('-');
    if (dash == std::string::npos || dash == 0) return {};
    dir.resize(dash);
    return dir.find('.') != std::string::npos ? dir : std::string{};
}

bool failed(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
}

std::string queryVersionName(JNIEnv* env, const std::string& package) {
    if (env->PushLocalFrame(16) != JNI_OK) return {};
    std::string result;
    do {
        jclass activityThread = env->FindClass("android/app/ActivityThread");
        if (failed(env) || !activityThread) break;
        jmethodID currentApplication =
            env->GetStaticMethodID(activityThread, "currentApplication", "()Landroid/app/Application;");
        if (failed(env) || !currentApplication) break;
        jobject app = env->CallStaticObjectMethod(activityThread, currentApplication);
        if (failed(env) || !app) break;
        jclass context = env->FindClass("android/content/Context");
        if (failed(env) || !context) break;
        jmethodID getPackageManager =
            env->GetMethodID(context, "getPackageManager", "()Landroid/content/pm/PackageManager;");
        if (failed(env) || !getPackageManager) break;
        jobject pm = env->CallObjectMethod(app, getPackageManager);
        if (failed(env) || !pm) break;
        jclass pmClass = env->FindClass("android/content/pm/PackageManager");
        if (failed(env) || !pmClass) break;
        jmethodID getPackageInfo =
            env->GetMethodID(pmClass, "getPackageInfo", "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;");
        if (failed(env) || !getPackageInfo) break;
        jstring name = env->NewStringUTF(package.c_str());
        if (failed(env) || !name) break;
        jobject info = env->CallObjectMethod(pm, getPackageInfo, name, 0);
        if (failed(env) || !info) break;  // NameNotFoundException
        jclass infoClass = env->FindClass("android/content/pm/PackageInfo");
        if (failed(env) || !infoClass) break;
        jfieldID versionName = env->GetFieldID(infoClass, "versionName", "Ljava/lang/String;");
        if (failed(env) || !versionName) break;
        auto value = static_cast<jstring>(env->GetObjectField(info, versionName));
        if (failed(env) || !value) break;
        if (const char* chars = env->GetStringUTFChars(value, nullptr)) {
            result = chars;
            env->ReleaseStringUTFChars(value, chars);
        }
    } while (false);
    env->PopLocalFrame(nullptr);
    return result;
}

}  // namespace
}  // namespace core::android

namespace core::backend {

std::string detectGameVersion() {
    JavaVM* vm = android::javaVm();
    if (!vm) return {};
    std::string package = android::packageFromPath(android::modulePath(defaultGameModule()));
    if (package.empty()) package = "com.mojang.minecraftpe";

    JNIEnv* env = nullptr;
    bool attached = false;
    const jint status = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (status == JNI_EDETACHED) {
        if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return {};
        attached = true;
    } else if (status != JNI_OK) {
        return {};
    }
    std::string version = android::queryVersionName(env, package);
    if (attached) vm->DetachCurrentThread();
    if (version.empty()) {
        coreLog().warn("could not read versionName of {}", package);
    } else {
        coreLog().debug("versionName of {} = {}", package, version);
    }
    return version;
}

}  // namespace core::backend
