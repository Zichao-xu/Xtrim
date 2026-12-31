// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

// The library that issues invitations. It has its own copy of the engine.
#include "flow.h"
#include <jni.h>

static _Thread_local struct {
    JNIEnv *env;
    jobject self;
    jmethodID offer;
} host;

static int offer(const char *text) {
    JNIEnv *e = host.env;
    jstring s = text ? (*e)->NewStringUTF(e, text) : NULL;
    int wanted = (*e)->CallBooleanMethod(e, host.self, host.offer, s);
    if (s) (*e)->DeleteLocalRef(e, s);
    return wanted && !(*e)->ExceptionCheck(e);
}

JNIEXPORT jint JNICALL Java_org_axisnetwork_xtrim_Invitation_run(
    JNIEnv *e, jobject self, jstring home, jbyteArray secret, jint seconds) {
    uint8_t key[32];
    if ((*e)->GetArrayLength(e, secret) != sizeof key) return -1;
    (*e)->GetByteArrayRegion(e, secret, 0, sizeof key, (jbyte *)key);
    host.env = e;
    host.self = self;
    host.offer = (*e)->GetMethodID(e, (*e)->GetObjectClass(e, self), "offer", "(Ljava/lang/String;)Z");
    const char *path = host.offer ? (*e)->GetStringUTFChars(e, home, NULL) : NULL;
    int rc = path ? flow_invite(path, key, seconds, offer) : -1;
    if (path) (*e)->ReleaseStringUTFChars(e, home, path);
    memset(key, 0, sizeof key);
    return rc;
}
