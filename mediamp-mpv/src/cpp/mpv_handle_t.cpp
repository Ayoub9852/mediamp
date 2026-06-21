// Copyright (C) 2024-2026 OpenAni and contributors.
//
// Use of this source code is governed by the Apache License version 2 license, which can be found at the following link.
//
// https://github.com/open-ani/mediamp/blob/main/LICENSE

#include <iostream>
#include <clocale>
#include <sstream>
#include <vector>
#include "mpv_handle_t.h"
#include "method_cache.h"
#include "compatible_thread.h"
#include "global_lock.h"
#include <mpv/render_gl.h>

#ifdef _WIN32
#include <windows.h>
#include <gl/GL.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#endif

extern "C" {
#include <libavcodec/jni.h>
}

#define CHECK_HANDLE() if (!handle_) { \
    LOG("mpv handle is not created when %s", __FUNCTION__); \
    return false; \
} \
if (destroyed_) { \
    LOG("mpv handle is destroyed when %s\n", __FUNCTION__); \
    return false; \
}
#define CHECK_HANDLE_RETURN_INT() if (!handle_) { \
    LOG("mpv handle is not created when %s", __FUNCTION__); \
    return 0; \
} \
if (destroyed_) { \
    LOG("mpv handle is destroyed when %s\n", __FUNCTION__); \
    return 0; \
}

namespace mediampv {

static const char* format_name(mpv_format format) {
switch (format) {
case MPV_FORMAT_NONE: return "none";
case MPV_FORMAT_STRING: return "string";
case MPV_FORMAT_OSD_STRING: return "osd-string";
case MPV_FORMAT_FLAG: return "flag";
case MPV_FORMAT_INT64: return "int64";
case MPV_FORMAT_DOUBLE: return "double";
case MPV_FORMAT_NODE: return "node";
case MPV_FORMAT_NODE_ARRAY: return "node-array";
case MPV_FORMAT_NODE_MAP: return "node-map";
case MPV_FORMAT_BYTE_ARRAY: return "byte-array";
default: return "unknown";
}
}

static void log_mpv_result(const char* operation, const char* name, int result) {
LOG("MPV_NATIVE %s name=%s result=%d error=%s\n",
operation,
name ? name : "",
result,
result < 0 ? mpv_error_string(result) : "success");
}

static bool native_trace_enabled() {
const char* value = std::getenv("NUVIO_MPV_NATIVE_TRACE");
return value && (std::strcmp(value, "1") == 0 ||
value && std::strcmp(value, "true") == 0 ||
value && std::strcmp(value, "TRUE") == 0);
}

#ifdef _WIN32
bool release_texture_impl(GLuint* texture_id, GLuint* framebuffer_object);
static void* get_proc_address_mpv(void* ctx, const char* name);

#define GL_FRAMEBUFFER            0x8D40
#define GL_COLOR_ATTACHMENT0      0x8CE0
#define GL_RGBA8                  0x8058
#define GL_FRAMEBUFFER_COMPLETE   0x8CD5
typedef void (APIENTRY *PFNGLGENFRAMEBUFFERSPROC)(GLsizei n, GLuint *framebuffers);
typedef void (APIENTRY *PFNGLBINDFRAMEBUFFERPROC)(GLenum target, GLuint framebuffer);
typedef void (APIENTRY *PFNGLFRAMEBUFFERTEXTURE2DPROC)(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level);
typedef void (APIENTRY *PFNGLDELETEFRAMEBUFFERSPROC)(GLsizei n, const GLuint *framebuffers);
typedef GLenum (APIENTRY *PFNGLCHECKFRAMEBUFFERSTATUSPROC)(GLenum target);

static PFNGLGENFRAMEBUFFERSPROC pfnGlGenFramebuffers = nullptr;
static PFNGLBINDFRAMEBUFFERPROC pfnGlBindFramebuffer = nullptr;
static PFNGLFRAMEBUFFERTEXTURE2DPROC pfnGlFramebufferTexture2D = nullptr;
static PFNGLDELETEFRAMEBUFFERSPROC pfnGlDeleteFramebuffers = nullptr;
static PFNGLCHECKFRAMEBUFFERSTATUSPROC pfnGlCheckFramebufferStatus = nullptr;

static bool gl_functions_loaded = false;
static bool load_gl_functions() {
if (gl_functions_loaded) return true;
pfnGlGenFramebuffers = (PFNGLGENFRAMEBUFFERSPROC)get_proc_address_mpv(nullptr, "glGenFramebuffers");
pfnGlBindFramebuffer = (PFNGLBINDFRAMEBUFFERPROC)get_proc_address_mpv(nullptr, "glBindFramebuffer");
pfnGlFramebufferTexture2D = (PFNGLFRAMEBUFFERTEXTURE2DPROC)get_proc_address_mpv(nullptr, "glFramebufferTexture2D");
pfnGlDeleteFramebuffers = (PFNGLDELETEFRAMEBUFFERSPROC)get_proc_address_mpv(nullptr, "glDeleteFramebuffers");
pfnGlCheckFramebufferStatus = (PFNGLCHECKFRAMEBUFFERSTATUSPROC)get_proc_address_mpv(nullptr, "glCheckFramebufferStatus");
gl_functions_loaded = pfnGlGenFramebuffers && pfnGlBindFramebuffer &&
pfnGlFramebufferTexture2D && pfnGlDeleteFramebuffers &&
pfnGlCheckFramebufferStatus;
return gl_functions_loaded;
}

#elif defined(__linux__) && !defined(__ANDROID__)
using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLbitfield = unsigned int;
using GLubyte = unsigned char;
using GLXContext = void*;
using GLXDisplay = void*;
using GLXDrawable = unsigned long;

bool release_texture_impl(GLuint* texture_id, GLuint* framebuffer_object);
static void* get_proc_address_mpv(void* ctx, const char* name);
static const char* env_or_empty(const char* name);
static void log_linux_render_environment(const char* phase, uintptr_t requested_context);

#define GL_ZERO                  0
#define GL_TEXTURE_2D            0x0DE1
#define GL_RGBA                  0x1908
#define GL_UNSIGNED_BYTE         0x1401
#define GL_NEAREST               0x2600
#define GL_TEXTURE_MIN_FILTER    0x2801
#define GL_TEXTURE_MAG_FILTER    0x2800
#define GL_FRAMEBUFFER           0x8D40
#define GL_COLOR_ATTACHMENT0     0x8CE0
#define GL_RGBA8                 0x8058
#define GL_FRAMEBUFFER_COMPLETE  0x8CD5
#define GL_COLOR_BUFFER_BIT      0x00004000

typedef void (*PFNGLGENTEXTURESPROC)(GLsizei n, GLuint *textures);
typedef void (*PFNGLBINDTEXTUREPROC)(GLenum target, GLuint texture);
typedef void (*PFNGLTEXIMAGE2DPROC)(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const void *pixels);
typedef void (*PFNGLTEXPARAMETERIPROC)(GLenum target, GLenum pname, GLint param);
typedef void (*PFNGLDELETETEXTURESPROC)(GLsizei n, const GLuint *textures);
typedef void (*PFNGLGENFRAMEBUFFERSPROC)(GLsizei n, GLuint *framebuffers);
typedef void (*PFNGLBINDFRAMEBUFFERPROC)(GLenum target, GLuint framebuffer);
typedef void (*PFNGLFRAMEBUFFERTEXTURE2DPROC)(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level);
typedef void (*PFNGLDELETEFRAMEBUFFERSPROC)(GLsizei n, const GLuint *framebuffers);
typedef GLenum (*PFNGLCHECKFRAMEBUFFERSTATUSPROC)(GLenum target);
typedef void (*PFNGLVIEWPORTPROC)(GLint x, GLint y, GLsizei width, GLsizei height);
typedef void (*PFNGLCLEARCOLORPROC)(float red, float green, float blue, float alpha);
typedef void (*PFNGLCLEARPROC)(GLbitfield mask);
typedef void (*PFNGLFINISHPROC)();
typedef void (*PFNGLREADPIXELSPROC)(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels);
typedef void* (*PFNGLXGETPROCADDRESSARBPROC)(const GLubyte *procName);
typedef GLXContext (*PFNGLXGETCURRENTCONTEXTPROC)();
typedef GLXDisplay (*PFNGLXGETCURRENTDISPLAYPROC)();
typedef GLXDrawable (*PFNGLXGETCURRENTDRAWABLEPROC)();

static PFNGLGENTEXTURESPROC pfnGlGenTextures = nullptr;
static PFNGLBINDTEXTUREPROC pfnGlBindTexture = nullptr;
static PFNGLTEXIMAGE2DPROC pfnGlTexImage2D = nullptr;
static PFNGLTEXPARAMETERIPROC pfnGlTexParameteri = nullptr;
static PFNGLDELETETEXTURESPROC pfnGlDeleteTextures = nullptr;
static PFNGLGENFRAMEBUFFERSPROC pfnGlGenFramebuffers = nullptr;
static PFNGLBINDFRAMEBUFFERPROC pfnGlBindFramebuffer = nullptr;
static PFNGLFRAMEBUFFERTEXTURE2DPROC pfnGlFramebufferTexture2D = nullptr;
static PFNGLDELETEFRAMEBUFFERSPROC pfnGlDeleteFramebuffers = nullptr;
static PFNGLCHECKFRAMEBUFFERSTATUSPROC pfnGlCheckFramebufferStatus = nullptr;
static PFNGLVIEWPORTPROC pfnGlViewport = nullptr;
static PFNGLCLEARCOLORPROC pfnGlClearColor = nullptr;
static PFNGLCLEARPROC pfnGlClear = nullptr;
static PFNGLFINISHPROC pfnGlFinish = nullptr;
static PFNGLREADPIXELSPROC pfnGlReadPixels = nullptr;
static PFNGLXGETPROCADDRESSARBPROC pfnGlXGetProcAddressARB = nullptr;
static PFNGLXGETCURRENTCONTEXTPROC pfnGlXGetCurrentContext = nullptr;
static PFNGLXGETCURRENTDISPLAYPROC pfnGlXGetCurrentDisplay = nullptr;
static PFNGLXGETCURRENTDRAWABLEPROC pfnGlXGetCurrentDrawable = nullptr;

static void* libgl_handle = nullptr;
static bool gl_functions_loaded = false;

static void* load_libgl_symbol(const char* name) {
if (!libgl_handle) {
libgl_handle = dlopen("libGL.so.1", RTLD_LAZY | RTLD_LOCAL);
if (!libgl_handle) libgl_handle = dlopen("libGL.so", RTLD_LAZY | RTLD_LOCAL);
}
return libgl_handle ? dlsym(libgl_handle, name) : nullptr;
}

static bool load_gl_functions() {
if (gl_functions_loaded) return true;

pfnGlXGetProcAddressARB = reinterpret_cast<PFNGLXGETPROCADDRESSARBPROC>(load_libgl_symbol("glXGetProcAddressARB"));
pfnGlXGetCurrentContext = reinterpret_cast<PFNGLXGETCURRENTCONTEXTPROC>(load_libgl_symbol("glXGetCurrentContext"));
pfnGlXGetCurrentDisplay = reinterpret_cast<PFNGLXGETCURRENTDISPLAYPROC>(load_libgl_symbol("glXGetCurrentDisplay"));
pfnGlXGetCurrentDrawable = reinterpret_cast<PFNGLXGETCURRENTDRAWABLEPROC>(load_libgl_symbol("glXGetCurrentDrawable"));

pfnGlGenTextures = reinterpret_cast<PFNGLGENTEXTURESPROC>(get_proc_address_mpv(nullptr, "glGenTextures"));
pfnGlBindTexture = reinterpret_cast<PFNGLBINDTEXTUREPROC>(get_proc_address_mpv(nullptr, "glBindTexture"));
pfnGlTexImage2D = reinterpret_cast<PFNGLTEXIMAGE2DPROC>(get_proc_address_mpv(nullptr, "glTexImage2D"));
pfnGlTexParameteri = reinterpret_cast<PFNGLTEXPARAMETERIPROC>(get_proc_address_mpv(nullptr, "glTexParameteri"));
pfnGlDeleteTextures = reinterpret_cast<PFNGLDELETETEXTURESPROC>(get_proc_address_mpv(nullptr, "glDeleteTextures"));
pfnGlGenFramebuffers = reinterpret_cast<PFNGLGENFRAMEBUFFERSPROC>(get_proc_address_mpv(nullptr, "glGenFramebuffers"));
pfnGlBindFramebuffer = reinterpret_cast<PFNGLBINDFRAMEBUFFERPROC>(get_proc_address_mpv(nullptr, "glBindFramebuffer"));
pfnGlFramebufferTexture2D = reinterpret_cast<PFNGLFRAMEBUFFERTEXTURE2DPROC>(get_proc_address_mpv(nullptr, "glFramebufferTexture2D"));
pfnGlDeleteFramebuffers = reinterpret_cast<PFNGLDELETEFRAMEBUFFERSPROC>(get_proc_address_mpv(nullptr, "glDeleteFramebuffers"));
pfnGlCheckFramebufferStatus = reinterpret_cast<PFNGLCHECKFRAMEBUFFERSTATUSPROC>(get_proc_address_mpv(nullptr, "glCheckFramebufferStatus"));
pfnGlViewport = reinterpret_cast<PFNGLVIEWPORTPROC>(get_proc_address_mpv(nullptr, "glViewport"));
pfnGlClearColor = reinterpret_cast<PFNGLCLEARCOLORPROC>(get_proc_address_mpv(nullptr, "glClearColor"));
pfnGlClear = reinterpret_cast<PFNGLCLEARPROC>(get_proc_address_mpv(nullptr, "glClear"));
pfnGlFinish = reinterpret_cast<PFNGLFINISHPROC>(get_proc_address_mpv(nullptr, "glFinish"));
pfnGlReadPixels = reinterpret_cast<PFNGLREADPIXELSPROC>(get_proc_address_mpv(nullptr, "glReadPixels"));

gl_functions_loaded = pfnGlXGetProcAddressARB && pfnGlXGetCurrentContext &&
pfnGlGenTextures && pfnGlBindTexture && pfnGlTexImage2D && pfnGlTexParameteri &&
pfnGlDeleteTextures && pfnGlGenFramebuffers && pfnGlBindFramebuffer &&
pfnGlFramebufferTexture2D && pfnGlDeleteFramebuffers && pfnGlCheckFramebufferStatus &&
pfnGlViewport && pfnGlClearColor && pfnGlClear && pfnGlFinish && pfnGlReadPixels;

if (!gl_functions_loaded) {
LOG("Linux OpenGL function load failed libGL=%s glXGetProcAddressARB=%p glXCurrentContext=%p glGenTextures=%p glGenFramebuffers=%p\n",
libgl_handle ? "loaded" : "missing",
reinterpret_cast<void*>(pfnGlXGetProcAddressARB),
reinterpret_cast<void*>(pfnGlXGetCurrentContext),
reinterpret_cast<void*>(pfnGlGenTextures),
reinterpret_cast<void*>(pfnGlGenFramebuffers));
}
return gl_functions_loaded;
}

static void* get_proc_address_mpv(void* ctx, const char* name) {
if (pfnGlXGetProcAddressARB) {
void* addr = pfnGlXGetProcAddressARB(reinterpret_cast<const GLubyte*>(name));
if (addr) return addr;
}
return load_libgl_symbol(name);
}

static const char* env_or_empty(const char* name) {
const char* value = std::getenv(name);
return value ? value : "";
}

static void log_linux_render_environment(const char* phase, uintptr_t requested_context) {
GLXContext current_context = pfnGlXGetCurrentContext ? pfnGlXGetCurrentContext() : nullptr;
GLXDisplay current_display = pfnGlXGetCurrentDisplay ? pfnGlXGetCurrentDisplay() : nullptr;
GLXDrawable current_drawable = pfnGlXGetCurrentDrawable ? pfnGlXGetCurrentDrawable() : 0;
LOG("Linux MPV render %s WAYLAND_DISPLAY=%s DISPLAY=%s XDG_SESSION_TYPE=%s requestedContext=0x%lx currentDisplay=%p currentDrawable=0x%lx currentContext=%p\n",
phase,
env_or_empty("WAYLAND_DISPLAY"),
env_or_empty("DISPLAY"),
env_or_empty("XDG_SESSION_TYPE"),
static_cast<unsigned long>(requested_context),
current_display,
static_cast<unsigned long>(current_drawable),
current_context);
}
#endif

CREATE_LOCK(global_guard);
JavaVM *global_jvm = nullptr;

void mpv_handle_t::create(JNIEnv *env, jobject app_context) {
FP;
LOCK(global_guard);

if (!global_jvm) {
env->GetJavaVM(&global_jvm);
if (!global_jvm) {
LOG("failed to get current jvm");
exit(1); // TODO: don't exit
}

av_jni_set_java_vm(global_jvm, &app_context);
}

jvm_ = global_jvm;
#if defined(__linux__) && !defined(__ANDROID__)
setlocale(LC_NUMERIC, "C");
LOG("forced LC_NUMERIC=C before mpv_create");
#endif
handle_ = mpv_create();

// use terminal log level but request verbose messages
// this way --msg-level can be used to adjust later
mpv_request_log_messages(handle_, "terminal-default");
mpv_set_option_string(handle_, "msg-level", "all=v");
}

bool mpv_handle_t::initialize() {
FP;

if (!handle_) return false;
if (mpv_initialize(handle_) < 0) {
LOG("failed to initialize mpv");
return false;
}

event_thread_ = std::make_shared<mediampv::compatible_thread>([&] {
event_loop(nullptr); });
if (!event_thread_->create()) {
LOG("failed to create event thread");
return false;
}

return true;
}

bool mpv_handle_t::set_event_listener(JNIEnv *env, jobject listener) {
FP;

if (event_listener_ && *event_listener_) {
env->DeleteGlobalRef(*event_listener_);
event_listener_ = nullptr;
}
mediampv::jni_cache_classes(env);

if (env->IsInstanceOf(listener, mediampv::jni_mediamp_clazz_EventListener) != JNI_TRUE) {
LOG("listener is not an instance of EventListener");
return false;
}

if (!event_listener_) event_listener_ = new jobject;
*event_listener_ = env->NewGlobalRef(listener);

return true;
}

bool mpv_handle_t::command(const char **args) {
FP;
CHECK_HANDLE()
if (!args || !args[0]) {
LOG("MPV_NATIVE command rejected: empty args\n");
return false;
}
std::ostringstream command_stream;
for (int i = 0; args && args[i]; ++i) {
if (i > 0) command_stream << ' ';
command_stream << args[i];
}
std::string command_name = command_stream.str();
int result = mpv_command(handle_, args);
log_mpv_result("command", command_name.c_str(), result);
return result >= 0;
}

bool mpv_handle_t::set_option(const char *key, const char *value) {
FP;
CHECK_HANDLE()
std::string name = std::string(key ? key : "") + "=" + (value ? value : "");
int result = mpv_set_option_string(handle_, key, value);
log_mpv_result("option", name.c_str(), result);
return result >= 0;
}

bool mpv_handle_t::get_property(const char *name, mpv_format format, void *out_result) {
FP;
CHECK_HANDLE()
int result = mpv_get_property(handle_, name, format, out_result);
std::string label = std::string(name ? name : "") + ":" + format_name(format);
if (native_trace_enabled() || result < 0) {
log_mpv_result("get-property", label.c_str(), result);
}
return result >= 0;
}

bool mpv_handle_t::set_property(const char *name, mpv_format format, void *in_value) {
FP;
CHECK_HANDLE()
std::string label = std::string(name ? name : "") + ":" + format_name(format);
if (!name || !in_value) {
LOG("MPV_NATIVE set-property rejected name=%s value=%p format=%s\n", name ? name : "<null>", in_value, format_name(format));
log_mpv_result("set-property", label.c_str(), MPV_ERROR_INVALID_PARAMETER);
return false;
}
int result = 0;
if (format == MPV_FORMAT_STRING) {
result = mpv_set_property_string(handle_, name, static_cast<const char *>(in_value));
} else {
result = mpv_set_property(handle_, name, format, in_value);
}
log_mpv_result("set-property", label.c_str(), result);
return result >= 0;
}

bool mpv_handle_t::observe_property(const char *property, mpv_format format, uint64_t reply_data) {
FP;
CHECK_HANDLE()
int result = mpv_observe_property(handle_, reply_data, property, format);
std::string label = std::string(property ? property : "") + ":" + format_name(format);
log_mpv_result("observe-property", label.c_str(), result);
return result >= 0;
}

bool mpv_handle_t::unobserve_property(uint64_t reply_data) {
FP;
CHECK_HANDLE()
int result = mpv_unobserve_property(handle_, reply_data);
log_mpv_result("unobserve-property", std::to_string(reply_data).c_str(), result);
return result >= 0;
}

CREATE_LOCK(surface_access_lock);

bool mpv_handle_t::attach_android_surface(JNIEnv *env, jobject surface) {
FP;
LOCK(surface_access_lock);
CHECK_HANDLE()

#ifdef __ANDROID__
if (surface_attached_) detach_android_surface(env);
if (env->IsInstanceOf(surface, mediampv::jni_mediamp_clazz_android_Surface) != JNI_TRUE) {
LOG("surface is not instance of android.view.Surface");
return false;
}

jobject ref = env->NewGlobalRef(surface);
int64_t wid = (int64_t)(intptr_t) ref;
surface_ = ref;
surface_attached_ = mpv_set_option(handle_, "wid", MPV_FORMAT_INT64, &wid) >= 0;

return surface_attached_;
#else
LOG("attach_android_surface is only implemented on Android");
return false;
#endif
}

bool mpv_handle_t::detach_android_surface(JNIEnv *env) {
FP;
LOCK(surface_access_lock);
CHECK_HANDLE()

#ifdef __ANDROID__
if (!surface_attached_) return false;

int64_t wid = 0;
bool result = mpv_set_option(handle_, "wid", MPV_FORMAT_INT64, (void*) &wid);
env->DeleteGlobalRef(surface_);
surface_attached_ = false;

return result;
#else
LOG("detach_android_surface is only implemented on Android");
return false;
#endif
}

#ifdef __ANDROID__
bool mpv_handle_t::attach_window_surface(int64_t wid) {
FP;
CHECK_HANDLE();
return mpv_set_option(handle_, "wid", MPV_FORMAT_INT64, &wid) >= 0;
}

bool mpv_handle_t::detach_window_surface() {
FP;
CHECK_HANDLE();
int64_t wid = 0;
return mpv_set_option(handle_, "wid", MPV_FORMAT_INT64, &wid) >= 0;
}
#endif

#ifdef _WIN32
bool mpv_handle_t::create_render_context(HDC device, HGLRC context) {
FP;
CHECK_HANDLE()

if (render_context_)
return true;

device_ = device;
context_ = context;

HDC old_dc = wglGetCurrentDC();
HGLRC old_ctx = wglGetCurrentContext();
wglMakeCurrent(device_, context_);

if (!load_gl_functions()) {
LOG("Failed to load OpenGL functions");
wglMakeCurrent(old_dc, old_ctx);
return false;
}

mpv_opengl_init_params gl_init_params{
.get_proc_address = get_proc_address_mpv,
.get_proc_address_ctx = nullptr
};
mpv_render_param params[] = {
{
MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)
},
{
MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init_params
},
{
MPV_RENDER_PARAM_INVALID, nullptr
},
};

	if (mpv_render_context_create(&render_context_, handle_, params) < 0) {
	render_context_ = nullptr;
	return false;
	}
	render_closing_ = false;

	wglMakeCurrent(old_dc, old_ctx);

return true;
}

static void* get_proc_address_mpv(void* ctx, const char* name) {
void* addr = (void*)wglGetProcAddress(name);
if (addr == nullptr || (reinterpret_cast<intptr_t>(addr) >= -1 && reinterpret_cast<intptr_t>(addr) <= 3)) {
static HMODULE opengl32 = LoadLibraryA("opengl32.dll");
if (opengl32) {
addr = (void*)GetProcAddress(opengl32, name);
}
}
return addr;
}

bool mpv_handle_t::destroy_render_context() {
	FP;
	CHECK_HANDLE()
	LOCK(texture_lock);

	if (!render_context_) {
	LOG("MPV_NATIVE render context free skipped reason=already-null handle=%p\n", handle_);
	return false;
	}

	LOG("MPV_NATIVE render context free start handle=%p renderContext=%p closing=%d\n",
	handle_, render_context_, render_closing_ ? 1 : 0);
	HDC old_dc = wglGetCurrentDC();
	HGLRC old_ctx = wglGetCurrentContext();
	wglMakeCurrent(device_, context_);

	mpv_render_context_free(render_context_);

wglMakeCurrent(old_dc, old_ctx);

	render_context_ = nullptr;
	LOG("MPV_NATIVE render context free end handle=%p\n", handle_);
	return true;
	}

GLuint mpv_handle_t::create_texture(int width, int height) {
FP;
CHECK_HANDLE_RETURN_INT()
LOCK(texture_lock);

HDC old_dc = wglGetCurrentDC();
HGLRC old_ctx = wglGetCurrentContext();
if (!wglMakeCurrent(device_, context_)) {
LOG("Failed to make OpenGL context current in create_texture");
return 0;
}

GLuint old_texture = texture_;
GLuint old_fbo = fbo_;
GLuint new_texture = GL_ZERO;
GLuint new_fbo = GL_ZERO;

glGenTextures(1, &new_texture);
glBindTexture(GL_TEXTURE_2D, new_texture);
glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0,
GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

pfnGlGenFramebuffers(1, &new_fbo);
pfnGlBindFramebuffer(GL_FRAMEBUFFER, new_fbo);
pfnGlFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
GL_TEXTURE_2D, new_texture, 0);

GLenum status = pfnGlCheckFramebufferStatus(GL_FRAMEBUFFER);
if (status != GL_FRAMEBUFFER_COMPLETE) {
LOG("Framebuffer not complete in create_texture: 0x%x", status);
release_texture_impl(&new_texture, &new_fbo);
pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);
wglMakeCurrent(old_dc, old_ctx);
return 0;
}

texture_ = new_texture;
fbo_ = new_fbo;

width_ = width;
height_ = height;

if (old_texture != GL_ZERO && old_fbo != GL_ZERO) {
release_texture_impl(&old_texture, &old_fbo);
}

pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);
wglMakeCurrent(old_dc, old_ctx);

return texture_;
}

bool mpv_handle_t::release_texture() {
FP;
CHECK_HANDLE()
LOCK(texture_lock);

width_ = 0;
height_ = 0;


HDC old_dc = wglGetCurrentDC();
HGLRC old_ctx = wglGetCurrentContext();
wglMakeCurrent(device_, context_);

bool released = release_texture_impl(&texture_, &fbo_);

wglMakeCurrent(old_dc, old_ctx);

return released;
}

bool release_texture_impl(GLuint* texture_id, GLuint* framebuffer_object) {
if (*texture_id == GL_ZERO || *framebuffer_object == GL_ZERO) return false;

GLuint textures_to_delete[1] = { *texture_id };
GLuint framebuffer_to_delete[1] = { *framebuffer_object };

glDeleteTextures(1, textures_to_delete);
pfnGlDeleteFramebuffers(1, framebuffer_to_delete);

*texture_id = GL_ZERO;
*framebuffer_object = GL_ZERO;
return true;
}

bool mpv_handle_t::render_frame() {
	CHECK_HANDLE()
	LOCK(texture_lock);

	if (render_closing_) {
	return false;
	}
	if (!render_context_ || !context_ || !device_ || !fbo_ || !texture_ || !width_ || !height_)
	return false;

HDC old_dc = wglGetCurrentDC();
HGLRC old_ctx = wglGetCurrentContext();
if (!wglMakeCurrent(device_, context_)) {
LOG("Failed to make OpenGL context current in render_frame");
return false;
}

// 绑定 FBO 并检查状态
pfnGlBindFramebuffer(GL_FRAMEBUFFER, fbo_);
GLenum status = pfnGlCheckFramebufferStatus(GL_FRAMEBUFFER);
if (status != GL_FRAMEBUFFER_COMPLETE) {
LOG("Framebuffer not complete: 0x%x", status);
wglMakeCurrent(old_dc, old_ctx);
return false;
}

// On resize, viewport can stay stale from previous dimensions on some drivers.
// Always force it to current render target size before asking mpv to render.
glViewport(0, 0, width_, height_);
glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
glClear(GL_COLOR_BUFFER_BIT);

mpv_opengl_fbo fbo_params{
static_cast<int>(fbo_), width_, height_, GL_RGBA8
};
mpv_render_param params[] = {
{
MPV_RENDER_PARAM_OPENGL_FBO, &fbo_params
},
{
MPV_RENDER_PARAM_INVALID, nullptr
},
};

// 无论是否有新帧，都调用 render（mpv 文档建议）
int render_result = mpv_render_context_render(render_context_, params);
if (render_result < 0) {
LOG("mpv_render_context_render failed: %d", render_result);
}

// 解绑 FBO
pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);

glFinish();
wglMakeCurrent(old_dc, old_ctx);

return render_result >= 0;
}

bool mpv_handle_t::debug_render_solid(float red, float green, float blue, float alpha) {
CHECK_HANDLE()
LOCK(texture_lock);

if (!context_ || !device_ || !fbo_ || !texture_ || !width_ || !height_)
return false;

HDC old_dc = wglGetCurrentDC();
HGLRC old_ctx = wglGetCurrentContext();
if (!wglMakeCurrent(device_, context_)) {
LOG("Failed to make OpenGL context current in debug_render_solid");
return false;
}

pfnGlBindFramebuffer(GL_FRAMEBUFFER, fbo_);
GLenum status = pfnGlCheckFramebufferStatus(GL_FRAMEBUFFER);
if (status != GL_FRAMEBUFFER_COMPLETE) {
LOG("Framebuffer not complete in debug_render_solid: 0x%x", status);
wglMakeCurrent(old_dc, old_ctx);
return false;
}

glViewport(0, 0, width_, height_);
glClearColor(red, green, blue, alpha);
glClear(GL_COLOR_BUFFER_BIT);
pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);
glFinish();
wglMakeCurrent(old_dc, old_ctx);

return true;
}

std::string mpv_handle_t::read_texture_stats() {
LOCK(texture_lock);

if (!context_ || !device_ || !fbo_ || !texture_ || !width_ || !height_)
return "unavailable";

HDC old_dc = wglGetCurrentDC();
HGLRC old_ctx = wglGetCurrentContext();
if (!wglMakeCurrent(device_, context_)) {
return "wglMakeCurrent=false";
}

pfnGlBindFramebuffer(GL_FRAMEBUFFER, fbo_);
GLenum status = pfnGlCheckFramebufferStatus(GL_FRAMEBUFFER);
if (status != GL_FRAMEBUFFER_COMPLETE) {
std::ostringstream failed;
failed << "fboStatus=0x" << std::hex << status;
wglMakeCurrent(old_dc, old_ctx);
return failed.str();
}

int sample_width = width_ < 64 ? width_ : 64;
int sample_height = height_ < 64 ? height_ : 64;
std::vector<unsigned char> pixels(sample_width * sample_height * 4);
glReadPixels(0, 0, sample_width, sample_height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

long long sum_r = 0;
long long sum_g = 0;
long long sum_b = 0;
long long non_black = 0;
for (int i = 0; i < sample_width * sample_height; ++i) {
unsigned char r = pixels[i * 4];
unsigned char g = pixels[i * 4 + 1];
unsigned char b = pixels[i * 4 + 2];
sum_r += r;
sum_g += g;
sum_b += b;
if (r > 3 || g > 3 || b > 3) {
non_black++;
}
}

pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);
wglMakeCurrent(old_dc, old_ctx);

int count = sample_width * sample_height;
std::ostringstream result;
result << "size=" << width_ << "x" << height_
<< " sample=" << sample_width << "x" << sample_height
<< " avgRgb=" << (sum_r / count) << "," << (sum_g / count) << "," << (sum_b / count)
<< " nonBlack=" << non_black << "/" << count;
return result.str();
}

#elif defined(__linux__) && !defined(__ANDROID__)
bool mpv_handle_t::create_render_context(uintptr_t device, uintptr_t context) {
FP;
CHECK_HANDLE()

if (render_context_)
return true;

device_ = device;
context_ = context;

if (!load_gl_functions()) {
log_linux_render_environment("createContext-loadGlFailed", context_);
return false;
}

log_linux_render_environment("createContext-start", context_);
GLXContext current_context = pfnGlXGetCurrentContext ? pfnGlXGetCurrentContext() : nullptr;
if (!current_context) {
LOG("Linux MPV render context creation failed: no current GLX/OpenGL context on this thread\n");
return false;
}
if (context_ != 0 && reinterpret_cast<uintptr_t>(current_context) != context_) {
LOG("Linux MPV render context warning: Skiko context pointer 0x%lx differs from current context %p\n",
static_cast<unsigned long>(context_), current_context);
}

mpv_opengl_init_params gl_init_params{
.get_proc_address = get_proc_address_mpv,
.get_proc_address_ctx = nullptr
};
mpv_render_param params[] = {
{
MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)
},
{
MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init_params
},
{
MPV_RENDER_PARAM_INVALID, nullptr
},
};

int result = mpv_render_context_create(&render_context_, handle_, params);
if (result < 0) {
LOG("Linux MPV render context creation failed result=%d error=%s context=0x%lx currentContext=%p WAYLAND_DISPLAY=%s DISPLAY=%s XDG_SESSION_TYPE=%s\n",
result,
mpv_error_string(result),
static_cast<unsigned long>(context_),
current_context,
env_or_empty("WAYLAND_DISPLAY"),
env_or_empty("DISPLAY"),
env_or_empty("XDG_SESSION_TYPE"));
render_context_ = nullptr;
return false;
}

	LOG("Linux MPV render context creation succeeded result=%d context=0x%lx currentContext=%p WAYLAND_DISPLAY=%s DISPLAY=%s XDG_SESSION_TYPE=%s\n",
	result,
	static_cast<unsigned long>(context_),
	current_context,
	env_or_empty("WAYLAND_DISPLAY"),
	env_or_empty("DISPLAY"),
	env_or_empty("XDG_SESSION_TYPE"));
	render_closing_ = false;
	return true;
	}

bool mpv_handle_t::destroy_render_context() {
	FP;
	CHECK_HANDLE()
	LOCK(texture_lock);

	if (!render_context_) {
	LOG("MPV_NATIVE render context free skipped reason=already-null handle=%p\n", handle_);
	return false;
	}

	LOG("MPV_NATIVE render context free start handle=%p renderContext=%p closing=%d\n",
	handle_, render_context_, render_closing_ ? 1 : 0);
	mpv_render_context_free(render_context_);
	render_context_ = nullptr;
	LOG("MPV_NATIVE render context free end handle=%p\n", handle_);
	return true;
	}

unsigned int mpv_handle_t::create_texture(int width, int height) {
FP;
CHECK_HANDLE_RETURN_INT()
LOCK(texture_lock);

if (!load_gl_functions()) {
log_linux_render_environment("createTexture-loadGlFailed", context_);
return 0;
}
if (!pfnGlXGetCurrentContext || !pfnGlXGetCurrentContext()) {
LOG("Linux create_texture failed: no current GL context width=%d height=%d\n", width, height);
return 0;
}

GLuint old_texture = texture_;
GLuint old_fbo = fbo_;
GLuint new_texture = GL_ZERO;
GLuint new_fbo = GL_ZERO;

pfnGlGenTextures(1, &new_texture);
pfnGlBindTexture(GL_TEXTURE_2D, new_texture);
pfnGlTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0,
GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

pfnGlTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
pfnGlTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

pfnGlGenFramebuffers(1, &new_fbo);
pfnGlBindFramebuffer(GL_FRAMEBUFFER, new_fbo);
pfnGlFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
GL_TEXTURE_2D, new_texture, 0);

GLenum status = pfnGlCheckFramebufferStatus(GL_FRAMEBUFFER);
if (status != GL_FRAMEBUFFER_COMPLETE) {
LOG("Linux framebuffer not complete in create_texture: status=0x%x texture=%u fbo=%u width=%d height=%d\n",
status, new_texture, new_fbo, width, height);
release_texture_impl(&new_texture, &new_fbo);
pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);
return 0;
}

texture_ = new_texture;
fbo_ = new_fbo;
width_ = width;
height_ = height;

if (old_texture != GL_ZERO && old_fbo != GL_ZERO) {
release_texture_impl(&old_texture, &old_fbo);
}

pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);
LOG("Linux create_texture success texture=%u fbo=%u width=%d height=%d context=0x%lx\n",
texture_, fbo_, width_, height_, static_cast<unsigned long>(context_));
return texture_;
}

bool mpv_handle_t::release_texture() {
FP;
CHECK_HANDLE()
LOCK(texture_lock);

width_ = 0;
height_ = 0;

if (!load_gl_functions()) return false;
return release_texture_impl(&texture_, &fbo_);
}

bool release_texture_impl(GLuint* texture_id, GLuint* framebuffer_object) {
if (*texture_id == GL_ZERO || *framebuffer_object == GL_ZERO) return false;

GLuint textures_to_delete[1] = { *texture_id };
GLuint framebuffer_to_delete[1] = { *framebuffer_object };

pfnGlDeleteTextures(1, textures_to_delete);
pfnGlDeleteFramebuffers(1, framebuffer_to_delete);

*texture_id = GL_ZERO;
*framebuffer_object = GL_ZERO;
return true;
}

bool mpv_handle_t::render_frame() {
	CHECK_HANDLE()
	LOCK(texture_lock);

	if (render_closing_) {
	return false;
	}
	if (!render_context_ || !fbo_ || !texture_ || !width_ || !height_)
	return false;
if (!load_gl_functions()) return false;
if (!pfnGlXGetCurrentContext || !pfnGlXGetCurrentContext()) {
LOG("Linux render_frame failed: no current GL context fbo=%u texture=%u size=%dx%d\n",
fbo_, texture_, width_, height_);
return false;
}

pfnGlBindFramebuffer(GL_FRAMEBUFFER, fbo_);
GLenum status = pfnGlCheckFramebufferStatus(GL_FRAMEBUFFER);
if (status != GL_FRAMEBUFFER_COMPLETE) {
LOG("Linux framebuffer not complete in render_frame: status=0x%x fbo=%u texture=%u size=%dx%d\n",
status, fbo_, texture_, width_, height_);
pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);
return false;
}

pfnGlViewport(0, 0, width_, height_);
pfnGlClearColor(0.0f, 0.0f, 0.0f, 1.0f);
pfnGlClear(GL_COLOR_BUFFER_BIT);

mpv_opengl_fbo fbo_params{
static_cast<int>(fbo_), width_, height_, GL_RGBA8
};
mpv_render_param params[] = {
{
MPV_RENDER_PARAM_OPENGL_FBO, &fbo_params
},
{
MPV_RENDER_PARAM_INVALID, nullptr
},
};

int render_result = mpv_render_context_render(render_context_, params);
if (render_result < 0) {
LOG("Linux mpv_render_context_render failed result=%d error=%s fbo=%u texture=%u size=%dx%d context=0x%lx\n",
render_result, mpv_error_string(render_result), fbo_, texture_, width_, height_, static_cast<unsigned long>(context_));
}

pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);
pfnGlFinish();
return render_result >= 0;
}

bool mpv_handle_t::debug_render_solid(float red, float green, float blue, float alpha) {
CHECK_HANDLE()
LOCK(texture_lock);

if (!fbo_ || !texture_ || !width_ || !height_)
return false;
if (!load_gl_functions()) return false;
if (!pfnGlXGetCurrentContext || !pfnGlXGetCurrentContext())
return false;

pfnGlBindFramebuffer(GL_FRAMEBUFFER, fbo_);
GLenum status = pfnGlCheckFramebufferStatus(GL_FRAMEBUFFER);
if (status != GL_FRAMEBUFFER_COMPLETE) {
LOG("Linux framebuffer not complete in debug_render_solid: status=0x%x fbo=%u texture=%u\n",
status, fbo_, texture_);
pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);
return false;
}

pfnGlViewport(0, 0, width_, height_);
pfnGlClearColor(red, green, blue, alpha);
pfnGlClear(GL_COLOR_BUFFER_BIT);
pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);
pfnGlFinish();
return true;
}

std::string mpv_handle_t::read_texture_stats() {
LOCK(texture_lock);

if (!fbo_ || !texture_ || !width_ || !height_)
return "unavailable";
if (!load_gl_functions())
return "loadGl=false";
if (!pfnGlXGetCurrentContext || !pfnGlXGetCurrentContext())
return "currentContext=false";

pfnGlBindFramebuffer(GL_FRAMEBUFFER, fbo_);
GLenum status = pfnGlCheckFramebufferStatus(GL_FRAMEBUFFER);
if (status != GL_FRAMEBUFFER_COMPLETE) {
std::ostringstream failed;
failed << "fboStatus=0x" << std::hex << status << " fbo=" << fbo_ << " texture=" << texture_;
pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);
return failed.str();
}

int sample_width = width_ < 64 ? width_ : 64;
int sample_height = height_ < 64 ? height_ : 64;
std::vector<unsigned char> pixels(sample_width * sample_height * 4);
pfnGlReadPixels(0, 0, sample_width, sample_height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

long long sum_r = 0;
long long sum_g = 0;
long long sum_b = 0;
long long non_black = 0;
for (int i = 0; i < sample_width * sample_height; ++i) {
unsigned char r = pixels[i * 4];
unsigned char g = pixels[i * 4 + 1];
unsigned char b = pixels[i * 4 + 2];
sum_r += r;
sum_g += g;
sum_b += b;
if (r > 3 || g > 3 || b > 3) {
non_black++;
}
}

pfnGlBindFramebuffer(GL_FRAMEBUFFER, 0);

int count = sample_width * sample_height;
std::ostringstream result;
result << "size=" << width_ << "x" << height_
<< " sample=" << sample_width << "x" << sample_height
<< " fbo=" << fbo_ << " texture=" << texture_
<< " avgRgb=" << (sum_r / count) << "," << (sum_g / count) << "," << (sum_b / count)
<< " nonBlack=" << non_black << "/" << count;
return result.str();
}
#endif

bool mpv_handle_t::destroy(JNIEnv *env) {
	FP;
	if (destroyed_) {
	LOG("mpv handle destroy ignored: already destroyed\n");
	return false;
}
if (!handle_) {
LOG("mpv handle is not created when destroy\n");
	return false;
	}

	LOG("MPV_NATIVE destroy enter handle=%p renderContext=%p thread=%p\n",
	handle_,
	#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
	render_context_,
	#else
	nullptr,
	#endif
	(void*)event_thread_.get());

	#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
	render_closing_ = true;
	{
	LOCK(texture_lock);
	if (render_context_) {
	LOG("MPV_NATIVE destroy render context free start handle=%p renderContext=%p\n", handle_, render_context_);
	mpv_render_context_free(render_context_);
	render_context_ = nullptr;
	LOG("MPV_NATIVE destroy render context free end handle=%p\n", handle_);
	} else {
	LOG("MPV_NATIVE destroy render context already null handle=%p\n", handle_);
	}
	}
	#endif

	destroyed_ = true;

	LOG("MPV_NATIVE destroy event loop wake start handle=%p\n", handle_);
	event_loop_request_exit = true;
	mpv_wakeup(handle_);
	LOG("MPV_NATIVE destroy event loop wake end handle=%p\n", handle_);

	if (!event_thread_) {
	LOG("event thread is not created when destroy mpv handle");
	return false;
	}
	LOG("MPV_NATIVE destroy event loop join start handle=%p\n", handle_);
	event_thread_->join();
	LOG("MPV_NATIVE destroy event loop join end handle=%p\n", handle_);

	if (event_listener_) {
	env->DeleteGlobalRef(*event_listener_);
	delete event_listener_;
	event_listener_ = nullptr;
	}
	LOG("MPV_NATIVE mpv_terminate_destroy start handle=%p\n", handle_);
	mpv_terminate_destroy(handle_);
	LOG("MPV_NATIVE mpv_terminate_destroy end handle=%p\n", handle_);
	handle_ = nullptr;

	LOG("MPV_NATIVE destroy complete\n");
	return true;
	}

} // namespace mediampv
