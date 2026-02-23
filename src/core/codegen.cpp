#include "codegen.h"
#include "jar.h"
#include <sstream>
#include <iomanip>
#include <chrono>
#include <algorithm>
#include <cstring>

CodeGen::CodeGen() : rng(std::random_device{}()) {
    auto now = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    rng.seed(static_cast<uint32_t>(now ^ (now >> 32)));
}

std::string CodeGen::rndName(int minLen, int maxLen) {
    static const char* ch = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    std::string r;
    r += ch[rng() % 52];
    int len = minLen + static_cast<int>(rng() % (maxLen - minLen + 1));
    for (int i = 0; i < len; i++) r += ch[rng() % 52];
    return r;
}

std::string CodeGen::generate(const std::vector<JarEntry>& classes,
                               const std::string& entryPoint, const std::string& platform,
                               const CodeGenConfig& config) {
    std::stringstream cpp;
    std::map<std::string, std::string> cVar;

    for (const auto& c : classes) {
        cVar[c.name] = rndName(8, 12);
    }

    uint32_t uid = static_cast<uint32_t>(rng()) & 0xFFFFFF;

    cpp << "#define _CRT_SECURE_NO_WARNINGS\n";
    cpp << "#include <windows.h>\n#include <jni.h>\n";
    cpp << "#include <stdio.h>\n#include <string.h>\n#include <stdarg.h>\n#include <string>\n#include <map>\n\n";

    cpp << "static JavaVM* g_jvm = nullptr;\n";
    cpp << "static JNIEnv* g_env = nullptr;\n";
    cpp << "static jobject g_loader = nullptr;\n";
    cpp << "static jmethodID g_loadClassMethod = nullptr;\n";
    cpp << "static HMODULE g_mod = nullptr;\n";
    cpp << "static DWORD g_start = 0;\n";
    cpp << "static const DWORD g_uid = 0x" << std::hex << uid << std::dec << ";\n";
    cpp << "static std::map<std::string, jclass> g_classes;\n\n";

    if (config.enableLogging) {
        cpp << "static FILE* g_log = nullptr;\n";
        cpp << "static void LOG(const char* lvl, const char* tag, const char* fmt, ...) {\n";
        cpp << "    DWORD t = GetTickCount() - g_start;\n";
        cpp << "    char buf[2048]; va_list args; va_start(args, fmt); vsnprintf(buf, sizeof(buf), fmt, args); va_end(args);\n";
        cpp << "    char line[2200]; snprintf(line, sizeof(line), \"[%u ms] [%s] %s: %s\\n\", t, lvl, tag, buf);\n";
        cpp << "    if (g_log) { fputs(line, g_log); fflush(g_log); }\n";
        cpp << "}\n";
        cpp << "static void InitLog() {\n";
        cpp << "    g_start = GetTickCount();\n";
        cpp << "    char path[MAX_PATH]; GetModuleFileNameA(g_mod, path, MAX_PATH);\n";
        cpp << "    char* dot = strrchr(path, '.'); if (dot) strcpy(dot, \"_log.txt\"); else strcat(path, \"_log.txt\");\n";
        cpp << "    g_log = fopen(path, \"w\");\n";
        cpp << "    if (g_log) {\n";
        cpp << "        SYSTEMTIME st; GetLocalTime(&st);\n";
        cpp << "        fprintf(g_log, \"JAR-TO-DLL Log [UID: 0x%06X]\\nDate: %04d-%02d-%02d %02d:%02d:%02d\\nPID: %u\\n\\n\",\n";
        cpp << "            g_uid, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId());\n";
        cpp << "        fflush(g_log);\n";
        cpp << "    }\n";
        cpp << "}\n";
        cpp << "static void CloseLog() { if (g_log) { fprintf(g_log, \"\\nClosed after %u ms\\n\", GetTickCount() - g_start); fclose(g_log); g_log = nullptr; } }\n\n";
    } else {
        cpp << "#define LOG(lvl, tag, fmt, ...) ((void)0)\n";
        cpp << "static void InitLog() { g_start = GetTickCount(); }\n";
        cpp << "static void CloseLog() {}\n\n";
    }

    cpp << "static bool AttachJVM() {\n";
    cpp << "    HMODULE jvmLib = GetModuleHandleA(\"jvm.dll\");\n";
    cpp << "    if (!jvmLib) { LOG(\"ERROR\", \"JVM\", \"jvm.dll not found\"); return false; }\n";
    cpp << "    typedef jint(JNICALL* GetVMs_t)(JavaVM**, jsize, jsize*);\n";
    cpp << "    GetVMs_t GetVMs = (GetVMs_t)GetProcAddress(jvmLib, \"JNI_GetCreatedJavaVMs\");\n";
    cpp << "    if (!GetVMs) { LOG(\"ERROR\", \"JVM\", \"JNI_GetCreatedJavaVMs not found\"); return false; }\n";
    cpp << "    jsize cnt = 0;\n";
    cpp << "    if (GetVMs(&g_jvm, 1, &cnt) != JNI_OK || cnt == 0) { LOG(\"ERROR\", \"JVM\", \"No JVM found\"); return false; }\n";
    cpp << "    jint r = g_jvm->GetEnv((void**)&g_env, JNI_VERSION_1_8);\n";
    cpp << "    if (r == JNI_EDETACHED) {\n";
    cpp << "        if (g_jvm->AttachCurrentThread((void**)&g_env, nullptr) != JNI_OK) { LOG(\"ERROR\", \"JVM\", \"AttachCurrentThread failed\"); return false; }\n";
    cpp << "    } else if (r != JNI_OK) { LOG(\"ERROR\", \"JVM\", \"GetEnv failed\"); return false; }\n";
    cpp << "    LOG(\"INFO\", \"JVM\", \"Attached\");\n";
    cpp << "    return true;\n";
    cpp << "}\n\n";

    cpp << "static void DetachJVM() {\n";
    cpp << "    if (g_loader) { g_env->DeleteGlobalRef(g_loader); g_loader = nullptr; }\n";
    cpp << "    if (g_jvm) { g_jvm->DetachCurrentThread(); g_env = nullptr; }\n";
    cpp << "}\n\n";

    cpp << "static jclass FindClassByLoader(const char* name) {\n";
    cpp << "    if (!g_env || !g_loader || !g_loadClassMethod) return nullptr;\n";
    cpp << "    std::string className(name);\n";
    cpp << "    for (char& c : className) { if (c == '/') c = '.'; }\n";
    cpp << "    jstring jName = g_env->NewStringUTF(className.c_str());\n";
    cpp << "    if (!jName) return nullptr;\n";
    cpp << "    jclass cls = (jclass)g_env->CallObjectMethod(g_loader, g_loadClassMethod, jName);\n";
    cpp << "    g_env->DeleteLocalRef(jName);\n";
    cpp << "    if (g_env->ExceptionCheck()) { g_env->ExceptionClear(); return nullptr; }\n";
    cpp << "    return cls;\n";
    cpp << "}\n\n";

    cpp << "static bool FindClassLoader() {\n";
    cpp << "    jclass threadClass = g_env->FindClass(\"java/lang/Thread\");\n";
    cpp << "    if (!threadClass) { LOG(\"ERROR\", \"Loader\", \"Thread class not found\"); return false; }\n";
    cpp << "    jclass mapClass = g_env->FindClass(\"java/util/Map\");\n";
    cpp << "    jclass setClass = g_env->FindClass(\"java/util/Set\");\n";
    cpp << "    if (!mapClass || !setClass) { LOG(\"ERROR\", \"Loader\", \"Map/Set class not found\"); return false; }\n";
    cpp << "    jmethodID getAllStackTraces = g_env->GetStaticMethodID(threadClass, \"getAllStackTraces\", \"()Ljava/util/Map;\");\n";
    cpp << "    jmethodID keySet = g_env->GetMethodID(mapClass, \"keySet\", \"()Ljava/util/Set;\");\n";
    cpp << "    jmethodID toArray = g_env->GetMethodID(setClass, \"toArray\", \"()[Ljava/lang/Object;\");\n";
    cpp << "    jmethodID getContextClassLoader = g_env->GetMethodID(threadClass, \"getContextClassLoader\", \"()Ljava/lang/ClassLoader;\");\n";
    cpp << "    jmethodID getName = g_env->GetMethodID(threadClass, \"getName\", \"()Ljava/lang/String;\");\n";
    cpp << "    if (!getAllStackTraces || !keySet || !toArray || !getContextClassLoader || !getName) {\n";
    cpp << "        LOG(\"ERROR\", \"Loader\", \"Methods not found\");\n";
    cpp << "        return false;\n";
    cpp << "    }\n";
    cpp << "    jobject stackMap = g_env->CallStaticObjectMethod(threadClass, getAllStackTraces);\n";
    cpp << "    jobject threadSet = g_env->CallObjectMethod(stackMap, keySet);\n";
    cpp << "    jobjectArray threads = (jobjectArray)g_env->CallObjectMethod(threadSet, toArray);\n";
    cpp << "    jint count = g_env->GetArrayLength(threads);\n";
    cpp << "    LOG(\"INFO\", \"Loader\", \"Found %d threads\", count);\n";
    cpp << "    for (jint i = 0; i < count; i++) {\n";
    cpp << "        jobject thread = g_env->GetObjectArrayElement(threads, i);\n";
    cpp << "        jstring name = (jstring)g_env->CallObjectMethod(thread, getName);\n";
    cpp << "        const char* nameChars = g_env->GetStringUTFChars(name, nullptr);\n";
    cpp << "        bool isRenderThread = std::string(nameChars) == \"Render thread\";\n";
    cpp << "        LOG(\"DEBUG\", \"Loader\", \"Thread: %s\", nameChars);\n";
    cpp << "        g_env->ReleaseStringUTFChars(name, nameChars);\n";
    cpp << "        g_env->DeleteLocalRef(name);\n";
    cpp << "        if (isRenderThread) {\n";
    cpp << "            jobject cl = g_env->CallObjectMethod(thread, getContextClassLoader);\n";
    cpp << "            if (cl) {\n";
    cpp << "                g_loader = g_env->NewGlobalRef(cl);\n";
    cpp << "                g_env->DeleteLocalRef(cl);\n";
    cpp << "                LOG(\"INFO\", \"Loader\", \"Found from Render thread\");\n";
    cpp << "            }\n";
    cpp << "        }\n";
    cpp << "        g_env->DeleteLocalRef(thread);\n";
    cpp << "        if (g_loader) break;\n";
    cpp << "    }\n";
    cpp << "    if (!g_loader) {\n";
    cpp << "        jclass currentThread = g_env->FindClass(\"java/lang/Thread\");\n";
    cpp << "        jmethodID currentThreadMethod = g_env->GetStaticMethodID(currentThread, \"currentThread\", \"()Ljava/lang/Thread;\");\n";
    cpp << "        jobject thread = g_env->CallStaticObjectMethod(currentThread, currentThreadMethod);\n";
    cpp << "        if (thread) {\n";
    cpp << "            jobject cl = g_env->CallObjectMethod(thread, getContextClassLoader);\n";
    cpp << "            if (cl) {\n";
    cpp << "                g_loader = g_env->NewGlobalRef(cl);\n";
    cpp << "                g_env->DeleteLocalRef(cl);\n";
    cpp << "                LOG(\"INFO\", \"Loader\", \"Found from current thread\");\n";
    cpp << "            }\n";
    cpp << "            g_env->DeleteLocalRef(thread);\n";
    cpp << "        }\n";
    cpp << "    }\n";
    cpp << "    g_env->DeleteLocalRef(threads);\n";
    cpp << "    g_env->DeleteLocalRef(threadSet);\n";
    cpp << "    g_env->DeleteLocalRef(stackMap);\n";
    cpp << "    if (!g_loader) { LOG(\"ERROR\", \"Loader\", \"ClassLoader not found\"); return false; }\n";
    cpp << "    jclass loaderClass = g_env->GetObjectClass(g_loader);\n";
    cpp << "    g_loadClassMethod = g_env->GetMethodID(loaderClass, \"loadClass\", \"(Ljava/lang/String;)Ljava/lang/Class;\");\n";
    cpp << "    if (!g_loadClassMethod) { LOG(\"ERROR\", \"Loader\", \"loadClass method not found\"); return false; }\n";
    cpp << "    return true;\n";
    cpp << "}\n\n";

    cpp << "static bool LoadClass(const char* name, jbyte* data, jsize size) {\n";
    cpp << "    jbyteArray arr = g_env->NewByteArray(size);\n";
    cpp << "    g_env->SetByteArrayRegion(arr, 0, size, data);\n";
    cpp << "    jclass loaderClass = g_env->GetObjectClass(g_loader);\n";
    cpp << "    jmethodID defineClass = g_env->GetMethodID(loaderClass, \"defineClass\", \"(Ljava/lang/String;[BII)Ljava/lang/Class;\");\n";
    cpp << "    if (!defineClass) {\n";
    cpp << "        jclass unsafeClass = g_env->FindClass(\"sun/misc/Unsafe\");\n";
    cpp << "        if (!unsafeClass) unsafeClass = g_env->FindClass(\"jdk/internal/misc/Unsafe\");\n";
    cpp << "        if (unsafeClass) {\n";
    cpp << "            jfieldID theUnsafe = g_env->GetStaticFieldID(unsafeClass, \"theUnsafe\", \"Lsun/misc/Unsafe;\");\n";
    cpp << "            if (!theUnsafe) theUnsafe = g_env->GetStaticFieldID(unsafeClass, \"theUnsafe\", \"Ljdk/internal/misc/Unsafe;\");\n";
    cpp << "            if (theUnsafe) {\n";
    cpp << "                jobject unsafe = g_env->GetStaticObjectField(unsafeClass, theUnsafe);\n";
    cpp << "                if (unsafe) {\n";
    cpp << "                    defineClass = g_env->GetMethodID(unsafeClass, \"defineClass\", \"(Ljava/lang/String;[BIILjava/lang/ClassLoader;Ljava/security/ProtectionDomain;)Ljava/lang/Class;\");\n";
    cpp << "                    if (defineClass) {\n";
    cpp << "                        std::string className(name);\n";
    cpp << "                        for (char& c : className) { if (c == '/') c = '.'; }\n";
    cpp << "                        jstring jName = g_env->NewStringUTF(className.c_str());\n";
    cpp << "                        jclass cls = (jclass)g_env->CallObjectMethod(unsafe, defineClass, jName, arr, 0, size, g_loader, nullptr);\n";
    cpp << "                        g_env->DeleteLocalRef(jName);\n";
    cpp << "                        g_env->DeleteLocalRef(arr);\n";
    cpp << "                        if (g_env->ExceptionCheck()) {\n";
    cpp << "                            g_env->ExceptionClear();\n";
    cpp << "                            LOG(\"ERROR\", \"Load\", \"Unsafe.defineClass failed: %s\", name);\n";
    cpp << "                            return false;\n";
    cpp << "                        }\n";
    cpp << "                        if (cls) {\n";
    cpp << "                            g_classes[name] = (jclass)g_env->NewGlobalRef(cls);\n";
    cpp << "                            g_env->DeleteLocalRef(cls);\n";
    cpp << "                            LOG(\"INFO\", \"Load\", \"Loaded via Unsafe: %s\", name);\n";
    cpp << "                            return true;\n";
    cpp << "                        }\n";
    cpp << "                    }\n";
    cpp << "                }\n";
    cpp << "            }\n";
    cpp << "        }\n";
    cpp << "        LOG(\"ERROR\", \"Load\", \"defineClass not found: %s\", name);\n";
    cpp << "        g_env->DeleteLocalRef(arr);\n";
    cpp << "        return false;\n";
    cpp << "    }\n";
    cpp << "    std::string className(name);\n";
    cpp << "    for (char& c : className) { if (c == '/') c = '.'; }\n";
    cpp << "    jstring jName = g_env->NewStringUTF(className.c_str());\n";
    cpp << "    jclass cls = (jclass)g_env->CallObjectMethod(g_loader, defineClass, jName, arr, 0, size);\n";
    cpp << "    g_env->DeleteLocalRef(jName);\n";
    cpp << "    g_env->DeleteLocalRef(arr);\n";
    cpp << "    if (g_env->ExceptionCheck()) {\n";
    cpp << "        g_env->ExceptionClear();\n";
    cpp << "        LOG(\"ERROR\", \"Load\", \"defineClass failed: %s\", name);\n";
    cpp << "        return false;\n";
    cpp << "    }\n";
    cpp << "    if (cls) {\n";
    cpp << "        g_classes[name] = (jclass)g_env->NewGlobalRef(cls);\n";
    cpp << "        g_env->DeleteLocalRef(cls);\n";
    cpp << "        LOG(\"INFO\", \"Load\", \"Loaded: %s\", name);\n";
    cpp << "        return true;\n";
    cpp << "    }\n";
    cpp << "    return false;\n";
    cpp << "}\n\n";

    cpp << "static bool InitMod(jclass cls, const char* name, const char* type) {\n";
    cpp << "    LOG(\"INFO\", \"Init\", \"Init %s (%s)\", name, type);\n";
    cpp << "    jmethodID ctor = g_env->GetMethodID(cls, \"<init>\", \"()V\");\n";
    cpp << "    if (g_env->ExceptionCheck()) { g_env->ExceptionClear(); return false; }\n";
    cpp << "    if (!ctor) { LOG(\"WARN\", \"Init\", \"%s: no default ctor\", name); return false; }\n";
    cpp << "    jobject obj = g_env->NewObject(cls, ctor);\n";
    cpp << "    if (g_env->ExceptionCheck()) { g_env->ExceptionClear(); return false; }\n";
    cpp << "    if (!obj) return false;\n";
    cpp << "    const char* method = nullptr;\n";
    cpp << "    if (strcmp(type, \"client\") == 0) method = \"onInitializeClient\";\n";
    cpp << "    else if (strcmp(type, \"server\") == 0) method = \"onInitializeServer\";\n";
    cpp << "    else method = \"onInitialize\";\n";
    cpp << "    jmethodID m = g_env->GetMethodID(cls, method, \"()V\");\n";
    cpp << "    if (g_env->ExceptionCheck()) g_env->ExceptionClear();\n";
    cpp << "    if (m) {\n";
    cpp << "        g_env->CallVoidMethod(obj, m);\n";
    cpp << "        if (g_env->ExceptionCheck()) { g_env->ExceptionClear(); }\n";
    cpp << "        else { LOG(\"INFO\", \"Init\", \"%s.%s() OK\", name, method); g_env->DeleteLocalRef(obj); return true; }\n";
    cpp << "    } else { LOG(\"WARN\", \"Init\", \"%s: no %s method\", name, method); }\n";
    cpp << "    g_env->DeleteLocalRef(obj);\n";
    cpp << "    return false;\n";
    cpp << "}\n\n";

    // Embed raw class data
    for (const auto& c : classes) {
        std::string var = cVar[c.name];
        cpp << "static jbyte " << var << "[] = {";
        for (size_t i = 0; i < c.data.size(); i++) {
            if (i % 20 == 0) cpp << "\n    ";
            cpp << (int)(int8_t)c.data[i];
            if (i < c.data.size() - 1) cpp << ",";
        }
        cpp << "\n};\n";
        cpp << "static const jsize " << var << "_sz = " << c.data.size() << ";\n\n";
    }

    std::vector<std::pair<std::string, std::string>> entryClasses;
    for (const auto& ep : config.fabricEntrypoints) {
        std::string cname = ep.className;
        std::replace(cname.begin(), cname.end(), '.', '/');
        entryClasses.push_back({cname, ep.type});
    }

    cpp << "static DWORD WINAPI MainThread(LPVOID) {\n";
    cpp << "    InitLog();\n";
    cpp << "    LOG(\"INFO\", \"Main\", \"Start [UID: 0x%06X]\", g_uid);\n";
    cpp << "    if (!AttachJVM()) { CloseLog(); return 1; }\n";
    cpp << "    if (!FindClassLoader()) { LOG(\"ERROR\", \"Main\", \"ClassLoader not found\"); DetachJVM(); CloseLog(); return 1; }\n";
    cpp << "    LOG(\"INFO\", \"Main\", \"Loading " << classes.size() << " classes\");\n";

    for (const auto& c : classes) {
        std::string cname = c.name;
        if (cname.size() > 6 && cname.substr(cname.size() - 6) == ".class") cname = cname.substr(0, cname.size() - 6);
        std::replace(cname.begin(), cname.end(), '.', '/');
        cpp << "    LoadClass(\"" << cname << "\", " << cVar[c.name] << ", " << cVar[c.name] << "_sz);\n";
    }

    cpp << "    LOG(\"INFO\", \"Main\", \"Init " << entryClasses.size() << " entrypoints\");\n";
    for (const auto& [cname, type] : entryClasses) {
        cpp << "    {\n";
        cpp << "        jclass cls = g_classes.count(\"" << cname << "\") ? g_classes[\"" << cname << "\"] : FindClassByLoader(\"" << cname << "\");\n";
        cpp << "        if (cls) InitMod(cls, \"" << cname << "\", \"" << type << "\");\n";
        cpp << "        else LOG(\"ERROR\", \"Init\", \"Class not found: " << cname << "\");\n";
        cpp << "    }\n";
    }

    cpp << "    LOG(\"INFO\", \"Main\", \"Done\");\n";
    cpp << "    return 0;\n";
    cpp << "}\n\n";

    if (config.enableUnload) {
        cpp << "static volatile bool g_unloading = false;\n\n";

        cpp << "static DWORD WINAPI UnhookThread(LPVOID) {\n";
        cpp << "    LOG(\"INFO\", \"Unhook\", \"Thread started\");\n";
        cpp << "    while (!g_unloading) {\n";
        cpp << "        if (GetAsyncKeyState(VK_DELETE) & 0x8000) {\n";
        cpp << "            g_unloading = true;\n";
        cpp << "            LOG(\"INFO\", \"Unhook\", \"DELETE pressed, unloading...\");\n";
        cpp << "            CloseLog();\n";
        cpp << "            Sleep(100);\n";
        cpp << "            FreeLibraryAndExitThread(g_mod, 0);\n";
        cpp << "        }\n";
        cpp << "        Sleep(50);\n";
        cpp << "    }\n";
        cpp << "    return 0;\n";
        cpp << "}\n\n";
    }

    cpp << "BOOL APIENTRY DllMain(HMODULE hMod, DWORD reason, LPVOID) {\n";
    cpp << "    if (reason == DLL_PROCESS_ATTACH) {\n";
    cpp << "        g_mod = hMod;\n";
    cpp << "        DisableThreadLibraryCalls(hMod);\n";
    cpp << "        CreateThread(nullptr, 0, MainThread, nullptr, 0, nullptr);\n";
    if (config.enableUnload) {
        cpp << "        CreateThread(nullptr, 0, UnhookThread, nullptr, 0, nullptr);\n";
    }
    cpp << "    }\n";
    cpp << "    return TRUE;\n";
    cpp << "}\n";

    return cpp.str();
}