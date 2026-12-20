#include <jni.h>
#include <stdlib.h>
#include <string.h>
#include "_cgo_export.h"

static JavaVM *vm;
static jclass core;
static jmethodID protectMethod, ownerMethod;

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *jvm, void *reserved) {
    JNIEnv *env = NULL;
    vm = jvm;
    if ((*vm)->GetEnv(vm,(void**)&env,JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass cls = (*env)->FindClass(env, "dev/folderproxy/app/Core");
    if (!cls) return JNI_ERR;
    core = (*env)->NewGlobalRef(env, cls);
    protectMethod = (*env)->GetStaticMethodID(env,core,"exempt","(I)Z");
    ownerMethod = (*env)->GetStaticMethodID(env,core,"owner","(ILjava/lang/String;ILjava/lang/String;I)Ljava/lang/String;");
    return protectMethod && ownerMethod ? JNI_VERSION_1_6 : JNI_ERR;
}

static JNIEnv *environment(int *detach) {
    JNIEnv *env = NULL;
    *detach = (*vm)->GetEnv(vm,(void**)&env,JNI_VERSION_1_6) == JNI_EDETACHED;
    if (*detach && (*vm)->AttachCurrentThread(vm,&env,NULL) != JNI_OK) return NULL;
    return env;
}

int exempt(int fd) {
    int detach;
    JNIEnv *env = environment(&detach);
    if (!env) return 0;
    int ok = (*env)->CallStaticBooleanMethod(env,core,protectMethod,fd);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); ok=0; }
    if (detach) (*vm)->DetachCurrentThread(vm);
    return ok;
}

char *owner(int proto, const char *src, int sp, const char *dst, int dp) {
    int detach;
    JNIEnv *env = environment(&detach);
    if (!env) return NULL;
    char *out = NULL;
    if ((*env)->PushLocalFrame(env,4)==0) {
        jstring a=(*env)->NewStringUTF(env,src), b=(*env)->NewStringUTF(env,dst);
        jstring s=(*env)->CallStaticObjectMethod(env,core,ownerMethod,proto,a,sp,b,dp);
        if (!(*env)->ExceptionCheck(env) && s) {
            const char *p=(*env)->GetStringUTFChars(env,s,NULL);
            if (p) { out=strdup(p); (*env)->ReleaseStringUTFChars(env,s,p); }
        }
        (*env)->PopLocalFrame(env,NULL);
    }
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (detach) (*vm)->DetachCurrentThread(vm);
    return out;
}

// Use byte arrays, not modified UTF-8: node names often include emoji.
JNIEXPORT jbyteArray JNICALL Java_dev_folderproxy_app_Core_exchange(
        JNIEnv *env, jclass cls, jint op, jbyteArray data, jint fd) {
    jsize len=(*env)->GetArrayLength(env,data);
    jbyte *body=(*env)->GetByteArrayElements(env,data,NULL);
    if (!body) return NULL;
    char *answer=runCore(op,body,len,fd);
    (*env)->ReleaseByteArrayElements(env,data,body,JNI_ABORT);
    jsize n=strlen(answer);
    jbyteArray result=(*env)->NewByteArray(env,n);
    if (result) (*env)->SetByteArrayRegion(env,result,0,n,(jbyte*)answer);
    free(answer);
    return result;
}
