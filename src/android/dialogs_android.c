/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* Android: Open / Save / folder / text windows through QlimActivity.java (packaging/android). They are called from
 * Q-LiM's own thread, which waits here until Android answers (the picker covers Q-LiM meanwhile). */
#include "dialogs_android.h"
#include <SDL.h>
#include <SDL_system.h>
#include <jni.h>
#include <stdio.h>
#include <string.h>

static SDL_sem *g_sem;
static char g_res[2048];

JNIEXPORT void JNICALL Java_org_libsdl_app_QlimActivity_nativeDialogDone(JNIEnv *env, jclass cls, jstring s)
{
    (void)cls;
    g_res[0] = '\0';
    if (s) {
        const char *c = (*env)->GetStringUTFChars(env, s, NULL);
        if (c) { snprintf(g_res, sizeof g_res, "%s", c); (*env)->ReleaseStringUTFChars(env, s, c); }
    }
    if (g_sem) SDL_SemPost(g_sem);
}

/* calls a static method of QlimActivity; with wait = true it waits for nativeDialogDone */
static bool call(const char *name, const char *sig, bool wait, int i0, const char *s0, const char *s1, const char *s2)
{
    JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
    jobject act = (jobject)SDL_AndroidGetActivity();
    if (!env || !act) return false;
    if (!g_sem) g_sem = SDL_CreateSemaphore(0);
    while (SDL_SemTryWait(g_sem) == 0) { }                  /* nothing old left over */
    jclass cls = (*env)->GetObjectClass(env, act);           /* (FindClass does not see app classes from here) */
    jmethodID m = (*env)->GetStaticMethodID(env, cls, name, sig);
    bool ok = false;
    if (m) {
        jstring j0 = s0 ? (*env)->NewStringUTF(env, s0) : NULL;
        jstring j1 = s1 ? (*env)->NewStringUTF(env, s1) : NULL;
        jstring j2 = s2 ? (*env)->NewStringUTF(env, s2) : NULL;
        if (!strcmp(sig, "(ILjava/lang/String;Ljava/lang/String;)V"))
            (*env)->CallStaticVoidMethod(env, cls, m, (jint)i0, j0, j1);
        else if (!strcmp(sig, "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V"))
            (*env)->CallStaticVoidMethod(env, cls, m, j0, j1, j2);
        else
            (*env)->CallStaticVoidMethod(env, cls, m);
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        else ok = true;
        if (j0) (*env)->DeleteLocalRef(env, j0);
        if (j1) (*env)->DeleteLocalRef(env, j1);
        if (j2) (*env)->DeleteLocalRef(env, j2);
    } else if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
    if (ok && wait) SDL_SemWait(g_sem);
    return ok;
}

static int file_dialog(int mode, const char *mime, const char *name, char *out, int out_size)
{
    if (!call("fileDialog", "(ILjava/lang/String;Ljava/lang/String;)V", true, mode, mime, name, NULL)) return 1;
    if (!g_res[0]) return 1;
    if (!strcmp(g_res, "?")) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Q-LiM",
            "Please choose a place on the phone's own storage or SD card (not \"Recent\" or a cloud service).", NULL);
        return 1;
    }
    snprintf(out, (size_t)out_size, "%s", g_res);
    return 0;
}

int qw_dlg_open_file(const char *title, const char *start_dir, const char *filter_name, const char *filter_ext,
                     char *out, int out_size)
{
    (void)title; (void)start_dir; (void)filter_name; (void)filter_ext;
    return file_dialog(0, "*/*", NULL, out, out_size);
}

int qw_dlg_save_file(const char *title, const char *start_path, const char *filter_name, const char *filter_ext,
                     char *out, int out_size)
{
    (void)title; (void)filter_name; (void)filter_ext;
    const char *b = start_path ? strrchr(start_path, '/') : NULL;
    const char *name = b ? b + 1 : (start_path ? start_path : "Untitled");
    return file_dialog(1, "application/octet-stream", name, out, out_size);
}

int qw_dlg_folder(const char *title, const char *start_dir, char *out, int out_size)
{
    (void)title; (void)start_dir;
    return file_dialog(2, NULL, NULL, out, out_size);
}

int qw_dlg_text(const char *title, const char *prompt, const char *initial, char *out, int out_size)
{
    if (!call("textDialog", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V", true, 0,
              title ? title : "Q-LiM", prompt ? prompt : "", initial ? initial : "")) return 1;
    if (!g_res[0]) return 1;
    snprintf(out, (size_t)out_size, "%s", g_res);
    return 0;
}

bool qa_has_all_files(void)
{
    JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
    jobject act = (jobject)SDL_AndroidGetActivity();
    if (!env || !act) return false;
    jclass cls = (*env)->GetObjectClass(env, act);
    jmethodID m = (*env)->GetStaticMethodID(env, cls, "hasAllFiles", "()Z");
    jboolean r = JNI_FALSE;
    if (m) r = (*env)->CallStaticBooleanMethod(env, cls, m);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); r = JNI_FALSE; }
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
    return r == JNI_TRUE;
}

void qa_ask_all_files(void)
{
    call("askAllFiles", "()V", true, 0, NULL, NULL, NULL);
}

/* for RtMidi's Android part (packaging/android/rtmidi-6.0.0-android.patch): the JNI environment of this thread */
JNIEnv *qlim_android_env(void) { return (JNIEnv *)SDL_AndroidGetJNIEnv(); }
