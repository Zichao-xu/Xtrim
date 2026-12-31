// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

#include "flow.h"
#include <jni.h>
#include <fcntl.h>
#include <unistd.h>

// PacketFlow runs all callbacks synchronously on the single Mesh thread.
static _Thread_local struct {
    JNIEnv *env;
    jobject service;
    jmethodID establish, peer, snapshot;
    int fd;
} worker;

static jstring text(const char *s) {
    JNIEnv *e = worker.env;
    return s ? (*e)->NewStringUTF(e, s) : NULL;
}

static int routes(const char *local, const FlowMember *members, int count, const char *dns) {
    JNIEnv *e = worker.env;
    if ((*e)->PushLocalFrame(e, count * 2 + 4) < 0) return 0;
    jclass string = (*e)->FindClass(e, "java/lang/String");
    jobjectArray peers = (*e)->NewObjectArray(e, count * 2, string, NULL);
    for (int i = 0; peers && i < count; i++) {
        (*e)->SetObjectArrayElement(e, peers, 2 * i, text(members[i].ip));
        if (!members[i].local) (*e)->SetObjectArrayElement(e, peers, 2 * i + 1, text(members[i].subnet));
    }
    int tun = peers ? (*e)->CallIntMethod(e, worker.service, worker.establish,
                                         text(local), peers, text(dns), FLOW_MTU) : -1;
    (*e)->PopLocalFrame(e, NULL);
    if (tun < 0 || (*e)->ExceptionCheck(e)) return 0;
    // Keep the descriptor number polled by AXIS stable across roster updates.
    int ok = dup3(tun, worker.fd, O_CLOEXEC) >= 0;
    close(tun);
    return ok;
}

static void report(const char *local, const FlowMember *members, int count, uint64_t rx, uint64_t tx,
                   const char *selected, const char *version) {
    JNIEnv *e = worker.env;
    if ((*e)->PushLocalFrame(e, count * 8 + 2) < 0) { flow_stop(); return; }
    for (int i = 0; i < count; i++) {
        const FlowMember *m = members + i;
        (*e)->CallVoidMethod(e, worker.service, worker.peer, text(m->ip), text(m->name), m->active,
                             text(m->exit), text(m->subnet), (jboolean)m->local,
                             text(m->path), text(m->internet), text(m->connection),
                             text(flow_exit_metrics(m, selected)));
        if ((*e)->ExceptionCheck(e)) break;
    }
    if (!(*e)->ExceptionCheck(e))
        (*e)->CallVoidMethod(e, worker.service, worker.snapshot,
                             text(local), text(version), (jlong)rx, (jlong)tx);
    (*e)->PopLocalFrame(e, NULL);
    if ((*e)->ExceptionCheck(e)) flow_stop();
}

JNIEXPORT void JNICALL Java_org_axisnetwork_xtrim_MeshService_runMesh(
    JNIEnv *e, jobject self, jstring home, jstring invite, jstring selected, jbyteArray founder) {
    jclass cls = (*e)->GetObjectClass(e, self);
    worker.env = e;
    worker.service = self;
    worker.establish = (*e)->GetMethodID(e, cls, "establish", "(Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;I)I");
    worker.peer = (*e)->GetMethodID(e, cls, "peer", "(Ljava/lang/String;Ljava/lang/String;ILjava/lang/String;Ljava/lang/String;ZLjava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V");
    worker.snapshot = (*e)->GetMethodID(e, cls, "snapshot", "(Ljava/lang/String;Ljava/lang/String;JJ)V");
    if ((*e)->ExceptionCheck(e)) return;
    const char *path = (*e)->GetStringUTFChars(e, home, NULL);
    const char *ticket = invite ? (*e)->GetStringUTFChars(e, invite, NULL) : NULL;
    const char *exit_id = selected ? (*e)->GetStringUTFChars(e, selected, NULL) : NULL;
    jbyte key[32];
    int found = founder && (*e)->GetArrayLength(e, founder) == sizeof key;
    if (found) (*e)->GetByteArrayRegion(e, founder, 0, sizeof key, key);
    // flow_run changes the process working directory and owns its fd.
    int cwd = open(".", O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (cwd >= 0 && path && (!invite || ticket) && (!selected || exit_id)) {
        worker.fd = open("/dev/null", O_RDWR | O_CLOEXEC);
        if (worker.fd >= 0) {
            flow_run((PacketFlow){worker.fd, routes, report, exit_id, found ? (const uint8_t *)key : NULL}, path, ticket);
            fchdir(cwd);
        }
    }
    memset(key, 0, sizeof key);
    if (cwd >= 0) close(cwd);
    if (exit_id) (*e)->ReleaseStringUTFChars(e, selected, exit_id);
    if (ticket) (*e)->ReleaseStringUTFChars(e, invite, ticket);
    if (path) (*e)->ReleaseStringUTFChars(e, home, path);
}

JNIEXPORT void JNICALL Java_org_axisnetwork_xtrim_MeshService_stopMesh(JNIEnv *e, jclass cls) {
    flow_stop();
}
