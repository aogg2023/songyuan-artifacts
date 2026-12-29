#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/vm_prot.h>
#include <pwd.h>
#include <stdint.h>
#include <sys/stat.h>
#include <mach-o/dyld.h>
#include <mach-o/fixup-chains.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#ifndef LC_DYLD_EXPORTS_TRIE
#define LC_DYLD_EXPORTS_TRIE 0x80000033
#endif
#include <objc/message.h>
#include <objc/runtime.h>
#if __has_include(<ptrauth.h>)
#include <ptrauth.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifndef DKIOCGETBLOCKSIZE
#define DKIOCGETBLOCKSIZE _IOR('d', 24, uint32_t)
#endif
#ifndef DKIOCGETBLOCKCOUNT
#define DKIOCGETBLOCKCOUNT _IOR('d', 25, uint64_t)
#endif

extern kern_return_t bootstrap_look_up(mach_port_t, const char *, mach_port_t *);
extern CFTypeRef MGCopyAnswer(CFStringRef key);

struct rb_rect_s {
	double x, y, w, h;
};

extern id objc_retain(id obj);
extern void objc_release(id obj);
extern void rb_animate(id ctx, id from, id to, id container, struct rb_rect_s off);

typedef struct {
	double x, y;
} rb_point;

#define EDGE_RIGHT 8ul
#define GESTURE_BEGAN 1
#define GESTURE_CHANGED 2
#define GESTURE_ENDED 3
#define GESTURE_CANCELLED 4
#define GESTURE_FAILED 5
#define POP_FRACTION 0.35
#define POP_VELOCITY 800.0

struct right_back {
	id nav;
	id forward;
	id proxy;
	id gesture;
	id percent;
	int interacting;
	double progress;
};

static Class proxy_class;
static void (*orig_will_appear)(id, SEL, signed char);
static void (*orig_set_delegate)(id, SEL, id);
static void install_app_fixes(void);
static int camera_exe(const char *exe);
static int swizzled;
static int app_fixed;
static unsigned long (*orig_music_auth)(id, SEL);
static id (*orig_music_dbpath)(id, SEL);
static id (*orig_px_app_library)(id, SEL);
static id (*orig_search_dir)(id, SEL);
static id (*orig_recent_url)(id, SEL);
static unsigned long (*orig_photos_sections)(id, SEL);
static unsigned long (*orig_photokit_sections)(id, SEL);
static unsigned long (*orig_photos_items)(id, SEL, unsigned long);
static unsigned long (*orig_photokit_items)(id, SEL, unsigned long);
static signed char (*orig_photos_empty)(id, SEL);
static signed char (*orig_photokit_empty)(id, SEL);
static id (*orig_photos_collection)(id, SEL, unsigned long);
static id (*orig_photokit_collection)(id, SEL, unsigned long);
static int photos_call_prints;
static CFTypeRef (*orig_mg_copy)(CFStringRef);
static CFTypeRef hook_mg_copy(CFStringRef key);
static uintptr_t strip_fn_ptr(void *p);
static int mg_rebind_slots;
static int mg_hook_ready;
static int gestalt_filled;
static void (*orig_av_startrunning)(id, SEL);
static id (*orig_cam_prewarm)(id, SEL);
static void (*orig_bw_prewarm)(id, SEL);
static id (*orig_ci_ctx_opts)(id, SEL, id);
static id (*orig_ci_eagl)(id, SEL, id, id);
static id (*orig_icon_ctx)(id, SEL);
static void (*orig_av_defaults)(id, SEL, id);
static id (*orig_fs_attrs)(id, SEL, id, id *);
static const char k_state = 0;

static void
say(const char *text)
{
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY);

	if (fd < 0) {
		return;
	}
	(void)write(fd, text, strlen(text));
	close(fd);
}

static const char *
executable_name(void)
{
	static char path[1024];
	uint32_t size = sizeof(path);
	char *slash;

	if (_NSGetExecutablePath(path, &size) != 0) {
		return "?";
	}
	slash = strrchr(path, '/');
	return slash != NULL ? slash + 1 : path;
}

static id
msg(id obj, const char *name)
{
	return ((id (*)(id, SEL))objc_msgSend)(obj, sel_registerName(name));
}

static id
msg_id(id obj, const char *name, id arg)
{
	return ((id (*)(id, SEL, id))objc_msgSend)(obj, sel_registerName(name), arg);
}

static void
msg_void_id(id obj, const char *name, id arg)
{
	((void (*)(id, SEL, id))objc_msgSend)(obj, sel_registerName(name), arg);
}

static void
msg_void_ulong(id obj, const char *name, unsigned long arg)
{
	((void (*)(id, SEL, unsigned long))objc_msgSend)(obj, sel_registerName(name), arg);
}

static signed char
msg_bool(id obj, const char *name)
{
	return ((signed char (*)(id, SEL))objc_msgSend)(obj, sel_registerName(name));
}

static signed char
msg_bool_id(id obj, const char *name, id arg)
{
	return ((signed char (*)(id, SEL, id))objc_msgSend)(obj, sel_registerName(name), arg);
}

static unsigned long
msg_ulong(id obj, const char *name)
{
	return ((unsigned long (*)(id, SEL))objc_msgSend)(obj, sel_registerName(name));
}

static id
nsstr(const char *text)
{
	return ((id (*)(Class, SEL, const char *))objc_msgSend)(objc_getClass("NSString"),
	    sel_registerName("stringWithUTF8String:"), text);
}

static rb_point
msg_point(id obj, const char *name, id view)
{
	rb_point (*fn)(id, SEL, id) = (rb_point (*)(id, SEL, id))objc_msgSend;

	return fn(obj, sel_registerName(name), view);
}

static struct rb_rect_s
msg_rect_id(id obj, const char *name, id arg)
{
	struct rb_rect_s (*fn)(id, SEL, id) = (struct rb_rect_s (*)(id, SEL, id))objc_msgSend;

	return fn(obj, sel_registerName(name), arg);
}

static struct rb_rect_s
frame_of(id view)
{
	struct rb_rect_s (*fn)(id, SEL) = (struct rb_rect_s (*)(id, SEL))objc_msgSend;

	return fn(view, sel_registerName("frame"));
}

static void
set_frame(id view, struct rb_rect_s rect)
{
	void (*fn)(id, SEL, struct rb_rect_s) =
	    (void (*)(id, SEL, struct rb_rect_s))objc_msgSend;

	fn(view, sel_registerName("setFrame:"), rect);
}

static struct right_back *
state_of(id obj)
{
	return (struct right_back *)objc_getAssociatedObject(obj, &k_state);
}

static int
is_nav(id obj)
{
	Class cls = objc_getClass("UINavigationController");

	return cls != NULL && obj != NULL && msg_bool_id(obj, "isKindOfClass:", (id)cls);
}

static int
inside_webkit(id view)
{
	Class cls = objc_getClass("WKWebView");
	id v;

	if (cls == NULL) {
		return 0;
	}
	for (v = view; v != NULL; v = msg(v, "superview")) {
		if (msg_bool_id(v, "isKindOfClass:", (id)cls)) {
			return 1;
		}
	}
	return 0;
}

static void
clear_percent(struct right_back *st)
{
	st->interacting = 0;
	st->progress = 0;
	if (st->percent != NULL) {
		objc_release(st->percent);
		st->percent = NULL;
	}
}

static signed char
should_begin(id self, SEL cmd, id gesture)
{
	struct right_back *st = state_of(self);
	id pop, coord, view, hit;
	rb_point velocity, location;
	unsigned long count;
	id (*hit_test)(id, SEL, rb_point, id);

	(void)cmd;
	if (st == NULL || st->nav == NULL || st->interacting) {
		return 0;
	}
	count = msg_ulong(msg(st->nav, "viewControllers"), "count");
	if (count < 2) {
		return 0;
	}
	pop = msg(st->nav, "interactivePopGestureRecognizer");
	if (pop != NULL && !msg_bool(pop, "isEnabled")) {
		return 0;
	}
	coord = msg(st->nav, "transitionCoordinator");
	if (coord != NULL) {
		return 0;
	}
	view = msg(gesture, "view");
	velocity = msg_point(gesture, "velocityInView:", view);
	if (!(velocity.x < 0 && velocity.x * velocity.x > velocity.y * velocity.y)) {
		return 0;
	}
	location = msg_point(gesture, "locationInView:", view);
	hit_test = (id (*)(id, SEL, rb_point, id))objc_msgSend;
	hit = hit_test(view, sel_registerName("hitTest:withEvent:"), location, NULL);
	if (inside_webkit(hit)) {
		return 0;
	}
	return 1;
}

static double
transition_duration(id self, SEL cmd, id ctx)
{
	(void)self;
	(void)cmd;
	(void)ctx;
	return 0.35;
}

static void
animate_transition(id self, SEL cmd, id ctx)
{
	id from_key = nsstr("UITransitionContextFromViewControllerKey");
	id to_key = nsstr("UITransitionContextToViewControllerKey");
	id from_vc = msg_id(ctx, "viewControllerForKey:", from_key);
	id to_vc = msg_id(ctx, "viewControllerForKey:", to_key);
	id from = msg(from_vc, "view");
	id to = msg(to_vc, "view");
	id container = msg(ctx, "containerView");
	struct rb_rect_s off;

	(void)self;
	(void)cmd;
	set_frame(to, msg_rect_id(ctx, "finalFrameForViewController:", to_vc));
	off = frame_of(from);
	off.x -= off.w;
	rb_animate(ctx, from, to, container, off);
}

static int
is_anim_sel(SEL sel)
{
	const char *name = sel_getName(sel);

	return strcmp(name, "navigationController:animationControllerForOperation:fromViewController:toViewController:") == 0;
}

static int
is_interact_sel(SEL sel)
{
	const char *name = sel_getName(sel);

	return strcmp(name, "navigationController:interactionControllerForAnimationController:") == 0;
}

static id
animation_controller(id self, SEL cmd, id nav, long operation, id from, id to)
{
	struct right_back *st = state_of(self);

	(void)nav;
	(void)operation;
	(void)from;
	(void)to;
	if (st != NULL && st->interacting) {
		return self;
	}
	if (st != NULL && st->forward != NULL && msg_bool_id(st->forward, "respondsToSelector:", (id)cmd)) {
		return ((id (*)(id, SEL, id, long, id, id))objc_msgSend)(st->forward, cmd, nav, operation, from, to);
	}
	return NULL;
}

static id
interaction_controller(id self, SEL cmd, id nav, id animator)
{
	struct right_back *st = state_of(self);

	(void)nav;
	if (st != NULL && st->interacting && st->percent != NULL && animator == (id)self) {
		return st->percent;
	}
	if (st != NULL && st->forward != NULL && msg_bool_id(st->forward, "respondsToSelector:", (id)cmd)) {
		return msg_id(st->forward, "navigationController:interactionControllerForAnimationController:", animator);
	}
	return NULL;
}

static signed char
responds(id self, SEL cmd, SEL sel)
{
	struct right_back *st = state_of(self);

	(void)cmd;
	if (is_anim_sel(sel) || is_interact_sel(sel)) {
		if (st != NULL && st->interacting) {
			return 1;
		}
		if (st != NULL && st->forward != NULL && msg_bool_id(st->forward, "respondsToSelector:", (id)sel)) {
			return 1;
		}
		return 0;
	}
	if (class_getInstanceMethod(proxy_class, sel) != NULL) {
		return 1;
	}
	return st != NULL && st->forward != NULL && msg_bool_id(st->forward, "respondsToSelector:", (id)sel);
}

static id
forward_target(id self, SEL cmd, SEL sel)
{
	struct right_back *st = state_of(self);

	(void)cmd;
	if (class_getInstanceMethod(proxy_class, sel) != NULL || is_anim_sel(sel) || is_interact_sel(sel)) {
		return NULL;
	}
	if (st != NULL && st->forward != NULL && msg_bool_id(st->forward, "respondsToSelector:", (id)sel)) {
		return st->forward;
	}
	return NULL;
}

static void
handle_right(id self, SEL cmd, id gesture)
{
	struct right_back *st = state_of(self);
	id view, popped;
	rb_point translation, velocity;
	long state;
	double width;

	(void)cmd;
	if (st == NULL || st->nav == NULL) {
		return;
	}
	state = (long)msg_ulong(gesture, "state");
	view = msg(gesture, "view");
	translation = msg_point(gesture, "translationInView:", view);
	width = frame_of(view).w;
	if (width < 1) {
		width = 1;
	}
	st->progress = -translation.x / width;
	if (st->progress < 0) {
		st->progress = 0;
	}
	if (st->progress > 1) {
		st->progress = 1;
	}
	if (state == GESTURE_BEGAN) {
		id percent_class = (id)objc_getClass("UIPercentDrivenInteractiveTransition");

		st->interacting = 1;
		st->percent = ((id (*)(id, SEL))objc_msgSend)(
		    ((id (*)(id, SEL))objc_msgSend)(percent_class, sel_registerName("alloc")),
		    sel_registerName("init"));
		popped = ((id (*)(id, SEL, signed char))objc_msgSend)(st->nav,
		    sel_registerName("popViewControllerAnimated:"), (signed char)1);
		if (popped == NULL) {
			clear_percent(st);
		}
		return;
	}
	if (st->percent == NULL) {
		return;
	}
	if (state == GESTURE_CHANGED) {
		((void (*)(id, SEL, double))objc_msgSend)(st->percent,
		    sel_registerName("updateInteractiveTransition:"), st->progress);
		return;
	}
	if (state == GESTURE_ENDED) {
		velocity = msg_point(gesture, "velocityInView:", view);
		if (st->progress > POP_FRACTION || velocity.x < -POP_VELOCITY) {
			msg(st->percent, "finishInteractiveTransition");
		} else {
			msg(st->percent, "cancelInteractiveTransition");
		}
		clear_percent(st);
		return;
	}
	if (state == GESTURE_CANCELLED || state == GESTURE_FAILED) {
		msg(st->percent, "cancelInteractiveTransition");
		clear_percent(st);
	}
}

static void
make_proxy_class(void)
{
	proxy_class = objc_allocateClassPair(objc_getClass("NSObject"), "RedwoodRightBack", 0);
	class_addMethod(proxy_class, sel_registerName("handleRightEdge:"), (IMP)handle_right, "v@:@");
	class_addMethod(proxy_class, sel_registerName("gestureRecognizerShouldBegin:"), (IMP)should_begin, "B@:@");
	class_addMethod(proxy_class, sel_registerName("transitionDuration:"), (IMP)transition_duration, "d@:@");
	class_addMethod(proxy_class, sel_registerName("animateTransition:"), (IMP)animate_transition, "v@:@");
	class_addMethod(proxy_class,
	    sel_registerName("navigationController:animationControllerForOperation:fromViewController:toViewController:"),
	    (IMP)animation_controller, "@@:@q@@");
	class_addMethod(proxy_class,
	    sel_registerName("navigationController:interactionControllerForAnimationController:"),
	    (IMP)interaction_controller, "@@:@@");
	class_addMethod(proxy_class, sel_registerName("respondsToSelector:"), (IMP)responds, "B@::");
	class_addMethod(proxy_class, sel_registerName("forwardingTargetForSelector:"), (IMP)forward_target, "@@::");
	objc_registerClassPair(proxy_class);
}

static void
set_delegate(id self, SEL cmd, id delegate)
{
	struct right_back *st = state_of(self);

	if (st == NULL || delegate == st->proxy) {
		orig_set_delegate(self, cmd, delegate);
		return;
	}
	if (st->forward != NULL) {
		objc_release(st->forward);
	}
	st->forward = delegate != NULL ? objc_retain(delegate) : NULL;
	orig_set_delegate(self, cmd, st->proxy);
}

static void
attach(id nav)
{
	struct right_back *st;
	id current, view, allocated;
	Class edge;

	if (state_of(nav) != NULL || proxy_class == NULL) {
		return;
	}
	edge = objc_getClass("UIScreenEdgePanGestureRecognizer");
	if (edge == NULL) {
		return;
	}
	st = calloc(1, sizeof(*st));
	if (st == NULL) {
		return;
	}
	st->nav = nav;
	st->proxy = ((id (*)(id, SEL))objc_msgSend)(
	    ((id (*)(id, SEL))objc_msgSend)((id)proxy_class, sel_registerName("alloc")),
	    sel_registerName("init"));
	objc_setAssociatedObject(nav, &k_state, (id)st, OBJC_ASSOCIATION_ASSIGN);
	objc_setAssociatedObject(st->proxy, &k_state, (id)st, OBJC_ASSOCIATION_ASSIGN);
	current = msg(nav, "delegate");
	if (current != NULL) {
		st->forward = objc_retain(current);
	}
	orig_set_delegate(nav, sel_registerName("setDelegate:"), st->proxy);
	allocated = ((id (*)(id, SEL))objc_msgSend)((id)edge, sel_registerName("alloc"));
	st->gesture = ((id (*)(id, SEL, id, SEL))objc_msgSend)(allocated,
	    sel_registerName("initWithTarget:action:"), st->proxy, sel_registerName("handleRightEdge:"));
	msg_void_ulong(st->gesture, "setEdges:", EDGE_RIGHT);
	msg_void_id(st->gesture, "setDelegate:", st->proxy);
	view = msg(nav, "view");
	msg_void_id(view, "addGestureRecognizer:", st->gesture);
}

static void
will_appear(id self, SEL cmd, signed char animated)
{
	id nav;

	orig_will_appear(self, cmd, animated);
	nav = is_nav(self) ? self : msg(self, "navigationController");
	if (nav != NULL) {
		attach(nav);
	}
}

static void
install_swizzle(const struct mach_header *header, intptr_t slide)
{
	Class view_class, nav_class;
	Method appear, set_delegate_method;
	char line[160];
	int n;

	(void)header;
	(void)slide;
	if (swizzled) {
		return;
	}
	view_class = objc_getClass("UIViewController");
	nav_class = objc_getClass("UINavigationController");
	if (view_class == NULL || nav_class == NULL) {
		return;
	}
	appear = class_getInstanceMethod(view_class, sel_registerName("viewWillAppear:"));
	set_delegate_method = class_getInstanceMethod(nav_class, sel_registerName("setDelegate:"));
	if (appear == NULL || set_delegate_method == NULL) {
		return;
	}
	make_proxy_class();
	orig_will_appear = (void (*)(id, SEL, signed char))method_getImplementation(appear);
	orig_set_delegate = (void (*)(id, SEL, id))method_getImplementation(set_delegate_method);
	method_setImplementation(appear, (IMP)will_appear);
	method_setImplementation(set_delegate_method, (IMP)set_delegate);
	swizzled = 1;
	n = snprintf(line, sizeof(line), "redwood: back: right edge in %s\n", executable_name());
	if (n > 0) {
		say(line);
	}
}

static int
probe_wanted(const char *name)
{
	return strcmp(name, "Music") == 0 || strcmp(name, "Podcasts") == 0 ||
	    strcmp(name, "MusicWidgets") == 0 || strcmp(name, "Camera") == 0 ||
	    strcmp(name, "FaceTime") == 0 || strcmp(name, "mediaserverd") == 0 ||
	    strcmp(name, "Photos") == 0 || strcmp(name, "Measure") == 0 ||
	    strcmp(name, "Magnifier") == 0;
}

static int
image_loaded(const char *needle)
{
	uint32_t i;
	uint32_t n = _dyld_image_count();

	for (i = 0; i < n; i++) {
		const char *image = _dyld_get_image_name(i);

		if (image != NULL && strstr(image, needle) != NULL) {
			return 1;
		}
	}
	return 0;
}

static const char *
ns_utf8(id obj)
{
	const char *text;

	if (obj == NULL) {
		return "NULL";
	}
	text = ((const char *(*)(id, SEL))objc_msgSend)(obj, sel_registerName("UTF8String"));
	return text != NULL ? text : "NULL";
}

static void
probe_later(void *ctx)
{
	const char *exe = executable_name();
	char line[240];
	int n;
	int cmcapture;
	int fig;
	mach_port_t port = MACH_PORT_NULL;
	kern_return_t kr;
	id lib;
	id path;
	id storage;
	struct stat st;
	int libraryavailable;
	int photosdb;
	mach_port_t bp = MACH_PORT_NULL;

	(void)ctx;
	if (!camera_exe(exe)) {
		install_app_fixes();
	}
	(void)task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &bp);
	if (strcmp(exe, "mediaserverd") == 0) {
		cmcapture = image_loaded("CMCapture.framework/CMCapture");
		fig = dlsym(RTLD_DEFAULT, "FigMediaServerStart") != NULL;
		kr = bootstrap_look_up(bp, "com.apple.coremedia.capturesource", &port);
		n = snprintf(line, sizeof(line),
		    "SONGYUAN PROBE_A: exe=%s cmcapture=%d fig=%d lookup=%d port=%u\n",
		    exe, cmcapture, fig, (int)kr, (unsigned)port);
		if (n > 0) {
			say(line);
		}
		return;
	}
	if (strcmp(exe, "Camera") == 0 || strcmp(exe, "FaceTime") == 0 ||
	    strcmp(exe, "Measure") == 0 || strcmp(exe, "Magnifier") == 0) {
		cmcapture = image_loaded("CMCapture.framework/CMCapture");
		kr = bootstrap_look_up(bp, "com.apple.coremedia.capturesource", &port);
		n = snprintf(line, sizeof(line),
		    "SONGYUAN PROBE_A: exe=%s cmcapture=%d lookup=%d port=%u\n",
		    exe, cmcapture, (int)kr, (unsigned)port);
		if (n > 0) {
			say(line);
		}
		return;
	}
	if (strcmp(exe, "Music") == 0 || strcmp(exe, "Podcasts") == 0 ||
	    strcmp(exe, "MusicWidgets") == 0) {
		lib = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("MPMediaLibrary"),
		    sel_registerName("defaultMediaLibrary"));
		path = lib != NULL ? msg(lib, "databasePath") : NULL;
		storage = lib != NULL ? msg(lib, "_MLCoreStorage") : NULL;
		n = snprintf(line, sizeof(line),
		    "SONGYUAN PROBE_A: exe=%s lib=%d path=%s storage=%d\n",
		    exe, lib != NULL, ns_utf8(path), storage != NULL);
		if (n > 0) {
			say(line);
		}
		return;
	}
	if (strcmp(exe, "Photos") == 0 || strcmp(exe, "MobileSlideShow") == 0) {
		libraryavailable = stat("/var/mobile/Media/PhotoData/Caches/libraryavailable", &st) == 0;
		photosdb = stat("/var/mobile/Media/PhotoData/Photos.sqlite", &st) == 0;
		n = snprintf(line, sizeof(line),
		    "SONGYUAN PROBE_A: exe=%s libraryavailable=%d photosdb=%d\n",
		    exe, libraryavailable, photosdb);
		if (n > 0) {
			say(line);
		}
	}
}

static void
photos_probe_now(void)
{
	const char *exe = executable_name();
	struct stat st;
	char line[240];
	int n;
	int libraryavailable;
	int photosdb;
	long long lasize;
	id phcls;
	id library;
	id assetcls;
	id fetch;
	unsigned long count;

	if (strcmp(exe, "MobileSlideShow") != 0 && strcmp(exe, "Photos") != 0) {
		return;
	}
	libraryavailable = stat("/var/mobile/Media/PhotoData/Caches/libraryavailable", &st) == 0;
	lasize = libraryavailable ? (long long)st.st_size : -1;
	photosdb = stat("/var/mobile/Media/PhotoData/Photos.sqlite", &st) == 0;
	(void)dlopen("/System/Library/Frameworks/Photos.framework/Photos", RTLD_NOW);
	phcls = (id)objc_getClass("PHPhotoLibrary");
	library = phcls != NULL ?
	    ((id (*)(id, SEL))objc_msgSend)(phcls, sel_registerName("sharedPhotoLibrary")) : NULL;
	assetcls = (id)objc_getClass("PHAsset");
	fetch = NULL;
	count = 0;
	if (assetcls != NULL) {
		fetch = ((id (*)(id, SEL, id))objc_msgSend)(assetcls,
		    sel_registerName("fetchAssetsWithOptions:"), NULL);
		if (fetch != NULL) {
			count = msg_ulong(fetch, "count");
		}
	}
	n = snprintf(line, sizeof(line),
	    "SONGYUAN PROBE_A: exe=%s libraryavailable=%d lasize=%lld photosdb=%d phlib=%d fetch=%d count=%lu\n",
	    exe, libraryavailable, lasize, photosdb, library != NULL, fetch != NULL, count);
	if (n > 0) {
		say(line);
	}
}

static void
ensure_shared_env(void)
{
	const char *env = getenv("IPHONE_SHARED_RESOURCES_DIRECTORY");
	char line[160];
	int n;

	if (env != NULL && env[0] != '\0') {
		return;
	}
	if (setenv("IPHONE_SHARED_RESOURCES_DIRECTORY", "/var/mobile", 1) != 0) {
		return;
	}
	n = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s shared=/var/mobile\n", executable_name());
	if (n > 0) {
		say(line);
	}
}

static unsigned long
music_auth(id self, SEL cmd)
{
	(void)self;
	(void)cmd;
	return 3;
}

static id
music_dbpath(id self, SEL cmd)
{
	id path;
	id cls;

	path = orig_music_dbpath != NULL ? orig_music_dbpath(self, cmd) : NULL;
	if (path != NULL) {
		return path;
	}
	(void)dlopen("/System/Library/PrivateFrameworks/MusicLibrary.framework/MusicLibrary",
	    RTLD_NOW);
	cls = (id)objc_getClass("ML3MusicLibrary");
	if (cls == NULL) {
		return nsstr("/var/mobile/Media/iTunes_Control/iTunes/MediaLibrary.sqlitedb");
	}
	path = ((id (*)(id, SEL))objc_msgSend)(cls,
	    sel_registerName("autoupdatingSharedLibraryPath"));
	if (path != NULL) {
		return path;
	}
	return nsstr("/var/mobile/Media/iTunes_Control/iTunes/MediaLibrary.sqlitedb");
}

static id
px_app_library(id self, SEL cmd)
{
	id lib;

	lib = orig_px_app_library != NULL ? orig_px_app_library(self, cmd) : NULL;
	if (lib != NULL) {
		return lib;
	}
	return ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("sharedPhotoLibrary"));
}

static id
search_dir(id self, SEL cmd)
{
	id path;

	path = orig_search_dir != NULL ? orig_search_dir(self, cmd) : NULL;
	if (path != NULL) {
		return path;
	}
	return nsstr("/var/mobile/Media/PhotoData/Caches/search");
}

static id
recent_url(id self, SEL cmd)
{
	(void)self;
	(void)cmd;
	return ((id (*)(id, SEL, id))objc_msgSend)((id)objc_getClass("NSURL"),
	    sel_registerName("fileURLWithPath:"),
	    nsstr("/var/mobile/Media/PhotoData/Caches/search/RecentSearches.plist"));
}

static unsigned long
photos_rewrite_sections(id self, SEL cmd, unsigned long (*orig)(id, SEL), const char *which)
{
	unsigned long n;
	unsigned long out;
	const char *cls;
	char line[220];
	int nw;

	n = orig != NULL ? orig(self, cmd) : 0;
	out = n;
	if (photos_call_prints < 8) {
		photos_call_prints++;
		cls = self != NULL ? class_getName(object_getClass(self)) : "nil";
		nw = snprintf(line, sizeof(line),
		    "SONGYUAN FIX: photos_sections called exe=%s which=%s class=%s n=%lu out=%lu\n",
		    executable_name(), which, cls != NULL ? cls : "?", n, out);
		if (nw > 0) {
			say(line);
		}
	}
	return out;
}

static unsigned long
photos_sections(id self, SEL cmd)
{
	return photos_rewrite_sections(self, cmd, orig_photos_sections, "PXPhotosDataSource");
}

static unsigned long
photokit_sections(id self, SEL cmd)
{
	return photos_rewrite_sections(self, cmd, orig_photokit_sections, "PXPhotoKitAssetsDataSource");
}

static unsigned long
photos_real_sections(id self, unsigned long (*orig)(id, SEL))
{
	if (orig == NULL || self == NULL) {
		return 0;
	}
	return orig(self, sel_registerName("numberOfSections"));
}

static unsigned long
photos_items_guard(id self, SEL cmd, unsigned long section,
    unsigned long (*orig_sections)(id, SEL),
    unsigned long (*orig_items)(id, SEL, unsigned long), const char *which)
{
	unsigned long n;
	unsigned long items;
	char line[200];
	int nw;

	n = photos_real_sections(self, orig_sections);
	if (n == 0) {
		if (photos_call_prints < 8) {
			photos_call_prints++;
			nw = snprintf(line, sizeof(line),
			    "SONGYUAN FIX: photos_items empty exe=%s which=%s section=%lu\n",
			    executable_name(), which, section);
			if (nw > 0) {
				say(line);
			}
		}
		return 0;
	}
	items = orig_items != NULL ? orig_items(self, cmd, section) : 0;
	return items;
}

static unsigned long
photos_items(id self, SEL cmd, unsigned long section)
{
	return photos_items_guard(self, cmd, section, orig_photos_sections, orig_photos_items,
	    "PXPhotosDataSource");
}

static unsigned long
photokit_items(id self, SEL cmd, unsigned long section)
{
	return photos_items_guard(self, cmd, section, orig_photokit_sections, orig_photokit_items,
	    "PXPhotoKitAssetsDataSource");
}

static signed char
photos_empty_guard(id self, SEL cmd, unsigned long (*orig_sections)(id, SEL),
    signed char (*orig_empty)(id, SEL), const char *which)
{
	unsigned long n;
	char line[180];
	int nw;

	n = photos_real_sections(self, orig_sections);
	if (n == 0) {
		if (photos_call_prints < 8) {
			photos_call_prints++;
			nw = snprintf(line, sizeof(line),
			    "SONGYUAN FIX: photos_empty exe=%s which=%s real_n=0 out=1\n",
			    executable_name(), which);
			if (nw > 0) {
				say(line);
			}
		}
		return 1;
	}
	return orig_empty != NULL ? orig_empty(self, cmd) : 0;
}

static signed char
photos_empty(id self, SEL cmd)
{
	return photos_empty_guard(self, cmd, orig_photos_sections, orig_photos_empty, "PXPhotosDataSource");
}

static signed char
photokit_empty(id self, SEL cmd)
{
	return photos_empty_guard(self, cmd, orig_photokit_sections, orig_photokit_empty,
	    "PXPhotoKitAssetsDataSource");
}

static id
photos_fallback_collection(void)
{
	Class colcls;
	Class assetcls;
	id fetch;
	id first;
	id assets;
	char line[180];
	int nw;

	(void)dlopen("/System/Library/Frameworks/Photos.framework/Photos", RTLD_NOW);
	colcls = objc_getClass("PHAssetCollection");
	assetcls = objc_getClass("PHAsset");
	first = NULL;
	if (colcls != NULL) {
		fetch = ((id (*)(id, SEL, long, long, id))objc_msgSend)((id)colcls,
		    sel_registerName("fetchAssetCollectionsWithType:subtype:options:"),
		    2L, 209L, NULL);
		if (fetch != NULL) {
			first = ((id (*)(id, SEL))objc_msgSend)(fetch, sel_registerName("firstObject"));
		}
	}
	if (first == NULL && colcls != NULL && assetcls != NULL) {
		assets = ((id (*)(id, SEL, id))objc_msgSend)((id)assetcls,
		    sel_registerName("fetchAssetsWithOptions:"), NULL);
		if (assets != NULL &&
		    class_getClassMethod(colcls,
			sel_registerName("transientAssetCollectionWithAssetFetchResult:title:")) != NULL) {
			first = ((id (*)(id, SEL, id, id))objc_msgSend)((id)colcls,
			    sel_registerName("transientAssetCollectionWithAssetFetchResult:title:"),
			    assets, nsstr("Library"));
		}
	}
	if (photos_call_prints < 8) {
		photos_call_prints++;
		nw = snprintf(line, sizeof(line),
		    "SONGYUAN FIX: photos_collection fallback exe=%s col=%d\n",
		    executable_name(), first != NULL);
		if (nw > 0) {
			say(line);
		}
	}
	return first;
}

static id
photos_collection_guard(id self, SEL cmd, unsigned long section,
    id (*orig)(id, SEL, unsigned long))
{
	id col;
	unsigned long n;
	unsigned long (*orig_sections)(id, SEL);

	orig_sections = orig == orig_photokit_collection ? orig_photokit_sections : orig_photos_sections;
	n = photos_real_sections(self, orig_sections);
	if (n == 0 || section >= n) {
		return photos_fallback_collection();
	}
	col = orig != NULL ? orig(self, cmd, section) : NULL;
	if (col != NULL) {
		return col;
	}
	return photos_fallback_collection();
}

static id
photos_collection(id self, SEL cmd, unsigned long section)
{
	return photos_collection_guard(self, cmd, section, orig_photos_collection);
}

static id
photokit_collection(id self, SEL cmd, unsigned long section)
{
	return photos_collection_guard(self, cmd, section, orig_photokit_collection);
}

static int
hook_ulong_method(const char *clsname, const char *selname,
    unsigned long (*repl)(id, SEL), unsigned long (**orig)(id, SEL))
{
	Class cls;
	Method method;

	cls = objc_getClass(clsname);
	if (cls == NULL) {
		return 0;
	}
	method = class_getInstanceMethod(cls, sel_registerName(selname));
	if (method == NULL || *orig != NULL) {
		return *orig != NULL;
	}
	*orig = (unsigned long (*)(id, SEL))method_getImplementation(method);
	method_setImplementation(method, (IMP)repl);
	return *orig != NULL;
}

static int
hook_items_method(const char *clsname, const char *selname,
    unsigned long (*repl)(id, SEL, unsigned long),
    unsigned long (**orig)(id, SEL, unsigned long))
{
	Class cls;
	Method method;

	cls = objc_getClass(clsname);
	if (cls == NULL) {
		return 0;
	}
	method = class_getInstanceMethod(cls, sel_registerName(selname));
	if (method == NULL || *orig != NULL) {
		return *orig != NULL;
	}
	*orig = (unsigned long (*)(id, SEL, unsigned long))method_getImplementation(method);
	method_setImplementation(method, (IMP)repl);
	return *orig != NULL;
}

static int
hook_bool_method(const char *clsname, const char *selname,
    signed char (*repl)(id, SEL), signed char (**orig)(id, SEL))
{
	Class cls;
	Method method;

	cls = objc_getClass(clsname);
	if (cls == NULL) {
		return 0;
	}
	method = class_getInstanceMethod(cls, sel_registerName(selname));
	if (method == NULL || *orig != NULL) {
		return *orig != NULL;
	}
	*orig = (signed char (*)(id, SEL))method_getImplementation(method);
	method_setImplementation(method, (IMP)repl);
	return *orig != NULL;
}

static int
hook_id_section_method(const char *clsname, const char *selname,
    id (*repl)(id, SEL, unsigned long), id (**orig)(id, SEL, unsigned long))
{
	Class cls;
	Method method;

	cls = objc_getClass(clsname);
	if (cls == NULL) {
		return 0;
	}
	method = class_getInstanceMethod(cls, sel_registerName(selname));
	if (method == NULL || *orig != NULL) {
		return *orig != NULL;
	}
	*orig = (id (*)(id, SEL, unsigned long))method_getImplementation(method);
	method_setImplementation(method, (IMP)repl);
	return *orig != NULL;
}

static int
cfstring_empty(CFTypeRef obj)
{
	if (obj == NULL) {
		return 1;
	}
	if (CFGetTypeID(obj) != CFStringGetTypeID()) {
		return 0;
	}
	return CFStringGetLength((CFStringRef)obj) < 1;
}

static CFTypeRef
copy_cstr_cf(const char *text)
{
	return CFStringCreateWithCString(kCFAllocatorDefault, text, kCFStringEncodingUTF8);
}

static CFTypeRef
copy_cf_as_string(CFTypeRef obj)
{
	const UInt8 *bytes;
	CFIndex len;

	if (obj == NULL) {
		return NULL;
	}
	if (CFGetTypeID(obj) == CFStringGetTypeID()) {
		CFRetain(obj);
		return obj;
	}
	if (CFGetTypeID(obj) != CFDataGetTypeID()) {
		return NULL;
	}
	len = CFDataGetLength((CFDataRef)obj);
	bytes = CFDataGetBytePtr((CFDataRef)obj);
	if (bytes == NULL || len < 1) {
		return NULL;
	}
	if (bytes[len - 1] == 0) {
		len -= 1;
	}
	if (len < 1) {
		return NULL;
	}
	return CFStringCreateWithBytes(kCFAllocatorDefault, bytes, len, kCFStringEncodingUTF8, false);
}

static CFTypeRef
copy_platform_prop(CFStringRef key)
{
	io_service_t platform;
	CFTypeRef prop;
	CFTypeRef text;

	platform = IOServiceGetMatchingService(0, IOServiceMatching("IOPlatformExpertDevice"));
	if (platform == 0) {
		return NULL;
	}
	prop = IORegistryEntryCreateCFProperty(platform, key, kCFAllocatorDefault, 0);
	IOObjectRelease(platform);
	text = copy_cf_as_string(prop);
	if (prop != NULL) {
		CFRelease(prop);
	}
	return text;
}

static CFTypeRef
copy_iodt_prop(CFStringRef key)
{
	io_registry_entry_t entry;
	CFTypeRef prop;
	CFTypeRef text;

	entry = IORegistryEntryFromPath(0, "IODeviceTree:/");
	if (entry == 0) {
		return NULL;
	}
	prop = IORegistryEntryCreateCFProperty(entry, key, kCFAllocatorDefault, 0);
	IOObjectRelease(entry);
	text = copy_cf_as_string(prop);
	if (prop != NULL) {
		CFRelease(prop);
	}
	return text;
}

static uint64_t
android_userdata_bytes(void)
{
	int fd;
	uint32_t bsize = 0;
	uint64_t bcount = 0;

	fd = open("/dev/ufsdata0", O_RDONLY);
	if (fd < 0) {
		return 0;
	}
	if (ioctl(fd, DKIOCGETBLOCKSIZE, &bsize) != 0 ||
	    ioctl(fd, DKIOCGETBLOCKCOUNT, &bcount) != 0 ||
	    bsize == 0 || bcount == 0) {
		close(fd);
		return 0;
	}
	close(fd);
	return (uint64_t)bsize * bcount;
}

static id
fs_attrs(id self, SEL cmd, id path, id *err)
{
	id dict;
	id mut;
	id num;
	uint64_t bytes;
	char line[160];
	int n;

	dict = orig_fs_attrs != NULL ? orig_fs_attrs(self, cmd, path, err) : NULL;
	bytes = android_userdata_bytes();
	if (dict == NULL || bytes == 0) {
		return dict;
	}
	mut = ((id (*)(id, SEL))objc_msgSend)(dict, sel_registerName("mutableCopy"));
	if (mut == NULL) {
		return dict;
	}
	num = ((id (*)(id, SEL, long long))objc_msgSend)(
	    (id)objc_getClass("NSNumber"), sel_registerName("numberWithLongLong:"),
	    (long long)bytes);
	((void (*)(id, SEL, id, id))objc_msgSend)(
	    mut, sel_registerName("setObject:forKey:"), num, nsstr("NSFileSystemSize"));
	n = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s fs_size userdata=%llu\n",
	    executable_name(), (unsigned long long)bytes);
	if (n > 0) {
		say(line);
	}
	return mut;
}

static void
install_storage_fixes(void)
{
	Class cls;
	Method method;

	cls = objc_getClass("NSFileManager");
	if (cls == NULL) {
		return;
	}
	method = class_getInstanceMethod(cls, sel_registerName("attributesOfFileSystemForPath:error:"));
	if (method != NULL && orig_fs_attrs == NULL) {
		orig_fs_attrs = (id (*)(id, SEL, id, id *))method_getImplementation(method);
		method_setImplementation(method, (IMP)fs_attrs);
	}
}

static int
key_is(CFStringRef key, const char *name)
{
	CFStringRef want;
	int eq;

	if (key == NULL) {
		return 0;
	}
	want = CFStringCreateWithCString(kCFAllocatorDefault, name, kCFStringEncodingUTF8);
	if (want == NULL) {
		return 0;
	}
	eq = CFStringCompare(key, want, 0) == kCFCompareEqualTo;
	CFRelease(want);
	return eq;
}

static CFTypeRef
copy_mg_fallback(CFStringRef key, CFTypeRef ans)
{
	CFTypeRef filled;

	filled = NULL;
	if (key_is(key, "TotalDiskCapacity") || key_is(key, "TotalDataCapacity")) {
		uint64_t bytes = android_userdata_bytes();
		if (bytes != 0) {
			filled = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &bytes);
			if (filled != NULL) {
				if (ans != NULL) {
					CFRelease(ans);
				}
				return filled;
			}
		}
	}
	if (!cfstring_empty(ans) && ans != NULL) {
		return ans;
	}
	if (key_is(key, "SerialNumber")) {
		filled = copy_platform_prop(CFSTR("IOPlatformSerialNumber"));
		if (cfstring_empty(filled)) {
			if (filled != NULL) {
				CFRelease(filled);
			}
			filled = copy_platform_prop(CFSTR("serial-number"));
		}
		if (cfstring_empty(filled)) {
			if (filled != NULL) {
				CFRelease(filled);
			}
			filled = copy_cstr_cf("a928b15f");
		}
	} else if (key_is(key, "ModelNumber")) {
		filled = copy_iodt_prop(CFSTR("model-number"));
		if (cfstring_empty(filled)) {
			if (filled != NULL) {
				CFRelease(filled);
			}
			filled = copy_platform_prop(CFSTR("model-number"));
		}
		if (cfstring_empty(filled)) {
			if (filled != NULL) {
				CFRelease(filled);
			}
			filled = copy_cstr_cf("M098FE");
		}
	} else if (key_is(key, "RegionInfo")) {
		filled = copy_iodt_prop(CFSTR("region-info"));
		if (cfstring_empty(filled)) {
			if (filled != NULL) {
				CFRelease(filled);
			}
			filled = copy_platform_prop(CFSTR("region-info"));
		}
		if (cfstring_empty(filled)) {
			if (filled != NULL) {
				CFRelease(filled);
			}
			filled = copy_cstr_cf("zh-CN");
		}
	}
	if (filled == NULL) {
		return ans;
	}
	if (ans != NULL) {
		CFRelease(ans);
	}
	return filled;
}

static int mg_serial_logged;
static int mg_orig_logged;

static int
mg_ptr_is_hook(void *p)
{
	return p != NULL &&
	    strip_fn_ptr(p) == strip_fn_ptr((void *)hook_mg_copy);
}

static int
mg_uleb(const uint8_t **pp, const uint8_t *end, uint64_t *out)
{
	uint64_t v = 0;
	int shift = 0;
	const uint8_t *p = *pp;

	while (p < end) {
		uint8_t b = *p++;
		v |= (uint64_t)(b & 0x7f) << shift;
		if ((b & 0x80) == 0) {
			*out = v;
			*pp = p;
			return 1;
		}
		shift += 7;
		if (shift > 63) {
			return 0;
		}
	}
	return 0;
}

static const uint8_t *
mg_linkedit_ptr(const struct mach_header_64 *hdr, intptr_t slide, uint32_t fileoff)
{
	const uint8_t *cmdp = (const uint8_t *)(hdr + 1);
	uint32_t i;

	for (i = 0; i < hdr->ncmds; i++) {
		const struct load_command *lc = (const struct load_command *)cmdp;
		if (lc->cmd == LC_SEGMENT_64) {
			const struct segment_command_64 *seg = (const struct segment_command_64 *)lc;
			if (strcmp(seg->segname, "__LINKEDIT") == 0) {
				return (const uint8_t *)((uintptr_t)slide + seg->vmaddr +
				    (fileoff - (uint32_t)seg->fileoff));
			}
		}
		cmdp += lc->cmdsize;
	}
	return NULL;
}

static void *
mg_symtab_find(const struct mach_header_64 *hdr, intptr_t slide, const char *want)
{
	const uint8_t *cmdp = (const uint8_t *)(hdr + 1);
	const struct symtab_command *st = NULL;
	const struct nlist_64 *syms;
	const char *strs;
	uint32_t i;

	for (i = 0; i < hdr->ncmds; i++) {
		const struct load_command *lc = (const struct load_command *)cmdp;
		if (lc->cmd == LC_SYMTAB) {
			st = (const struct symtab_command *)lc;
			break;
		}
		cmdp += lc->cmdsize;
	}
	if (st == NULL || st->nsyms == 0) {
		return NULL;
	}
	syms = (const struct nlist_64 *)mg_linkedit_ptr(hdr, slide, st->symoff);
	strs = (const char *)mg_linkedit_ptr(hdr, slide, st->stroff);
	if (syms == NULL || strs == NULL) {
		return NULL;
	}
	for (i = 0; i < st->nsyms; i++) {
		const char *nm;
		uint8_t type = syms[i].n_type;
		if ((type & N_STAB) != 0 || (type & N_TYPE) != N_SECT) {
			continue;
		}
		if (syms[i].n_un.n_strx == 0) {
			continue;
		}
		nm = strs + syms[i].n_un.n_strx;
		if (nm[0] == '_') {
			nm++;
		}
		if (strcmp(nm, want) == 0) {
			return (void *)((uintptr_t)slide + (uintptr_t)syms[i].n_value);
		}
	}
	return NULL;
}

static void *
mg_trie_find(const uint8_t *trie, uint32_t size, const char *want, const void *hdr)
{
	const uint8_t *end = trie + size;
	const uint8_t *p = trie;
	const char *s = want;

	if (trie == NULL || size == 0) {
		return NULL;
	}
	while (p != NULL && p < end) {
		uint64_t term = 0;
		const uint8_t *node = p;
		uint8_t nchild;
		uint8_t i;
		int matched = 0;

		if (!mg_uleb(&p, end, &term)) {
			return NULL;
		}
		if (term != 0 && s[0] == 0) {
			uint64_t flags = 0;
			uint64_t addr = 0;
			const uint8_t *tp = node + (p - node);
			if (!mg_uleb(&tp, end, &flags)) {
				return NULL;
			}
			if ((flags & 0x08) == 0 && (flags & 0x10) == 0) {
				if (!mg_uleb(&tp, end, &addr)) {
					return NULL;
				}
				return (void *)((uintptr_t)hdr + (uintptr_t)addr);
			}
			return NULL;
		}
		p = node + (p - node) + term;
		if (p >= end) {
			return NULL;
		}
		nchild = *p++;
		for (i = 0; i < nchild; i++) {
			const char *edge = (const char *)p;
			size_t elen = 0;
			uint64_t next = 0;
			while (p < end && *p != 0) {
				p++;
				elen++;
			}
			if (p >= end) {
				return NULL;
			}
			p++;
			if (!mg_uleb(&p, end, &next)) {
				return NULL;
			}
			if (!matched && strncmp(s, edge, elen) == 0) {
				s += elen;
				p = trie + next;
				matched = 1;
				break;
			}
		}
		if (!matched) {
			return NULL;
		}
	}
	return NULL;
}

static void *
mg_image_export(const struct mach_header *mh, intptr_t slide, const char *want)
{
	const struct mach_header_64 *hdr = (const struct mach_header_64 *)mh;
	const uint8_t *cmdp;
	uint32_t i;
	void *found;

	if (hdr == NULL || hdr->magic != MH_MAGIC_64) {
		return NULL;
	}
	found = mg_symtab_find(hdr, slide, want);
	if (found != NULL) {
		return found;
	}
	cmdp = (const uint8_t *)(hdr + 1);
	for (i = 0; i < hdr->ncmds; i++) {
		const struct load_command *lc = (const struct load_command *)cmdp;
		uint32_t off = 0;
		uint32_t sz = 0;
		if (lc->cmd == LC_DYLD_EXPORTS_TRIE) {
			const struct linkedit_data_command *dc = (const struct linkedit_data_command *)lc;
			off = dc->dataoff;
			sz = dc->datasize;
		} else if (lc->cmd == LC_DYLD_INFO_ONLY || lc->cmd == LC_DYLD_INFO) {
			const struct dyld_info_command *di = (const struct dyld_info_command *)lc;
			off = di->export_off;
			sz = di->export_size;
		}
		if (off != 0 && sz != 0) {
			const uint8_t *trie = mg_linkedit_ptr(hdr, slide, off);
			found = mg_trie_find(trie, sz, want, hdr);
			if (found != NULL) {
				return found;
			}
			if (want[0] != '_') {
				char under[64];
				size_t nlen = strlen(want);
				if (nlen + 2 < sizeof(under)) {
					under[0] = '_';
					memcpy(under + 1, want, nlen + 1);
					found = mg_trie_find(trie, sz, under, hdr);
					if (found != NULL) {
						return found;
					}
				}
			}
		}
		cmdp += lc->cmdsize;
	}
	return NULL;
}

static void *
find_real_mg_copy(void)
{
	uint32_t i;
	uint32_t n;

	(void)dlopen("/usr/lib/libMobileGestalt.dylib", RTLD_NOW);
	n = _dyld_image_count();
	for (i = 0; i < n; i++) {
		const char *name = _dyld_get_image_name(i);
		void *p;
		if (name == NULL || strstr(name, "libMobileGestalt") == NULL) {
			continue;
		}
		p = mg_image_export(_dyld_get_image_header(i),
		    _dyld_get_image_vmaddr_slide(i), "MGCopyAnswer");
		if (p != NULL && !mg_ptr_is_hook(p)) {
			return p;
		}
	}
	return NULL;
}

static void
resolve_mg_copy(void)
{
	void *real;

	if (orig_mg_copy != NULL && !mg_ptr_is_hook((void *)orig_mg_copy)) {
		return;
	}
	orig_mg_copy = NULL;
	real = find_real_mg_copy();
	if (real != NULL) {
		orig_mg_copy = (CFTypeRef (*)(CFStringRef))real;
		if (mg_orig_logged == 0) {
			char line[160];
			int n = snprintf(line, sizeof(line),
			    "SONGYUAN FIX: exe=%s mg_orig real=1\n", executable_name());
			mg_orig_logged = 1;
			if (n > 0) {
				say(line);
			}
		}
	}
}

static CFTypeRef
hook_mg_copy(CFStringRef key)
{
	CFTypeRef ans;
	CFTypeRef out;

	resolve_mg_copy();
	if (orig_mg_copy != NULL && mg_ptr_is_hook((void *)orig_mg_copy)) {
		orig_mg_copy = NULL;
		resolve_mg_copy();
	}
	ans = (orig_mg_copy != NULL && key != NULL &&
	    !mg_ptr_is_hook((void *)orig_mg_copy)) ? orig_mg_copy(key) : NULL;
	out = copy_mg_fallback(key, ans);
	if (mg_serial_logged == 0 && key_is(key, "SerialNumber")) {
		char line[160];
		int n;

		mg_serial_logged = 1;
		n = snprintf(line, sizeof(line),
		    "SONGYUAN FIX: exe=%s mg_serial hooked=1\n", executable_name());
		if (n > 0) {
			say(line);
		}
	}
	return out;
}

__attribute__((used, section("__DATA,__interpose")))
static const struct {
	const void *replacement;
	const void *replacee;
} mg_interpose = {
	(const void *)hook_mg_copy,
	(const void *)MGCopyAnswer,
};

static CFTypeRef
copy_mg_answer(CFStringRef key)
{
	return hook_mg_copy(key);
}

static int
name_is_mg(const char *name)
{
	if (name == NULL) {
		return 0;
	}
	if (name[0] == '_') {
		name++;
	}
	return strcmp(name, "MGCopyAnswer") == 0;
}

static void *
sign_hook_ptr(void *fn, void *slot, int auth, int key, uint16_t diversity, int addr_div)
{
#if __has_feature(ptrauth_calls)
	uint64_t disc;

	if (!auth) {
		return fn;
	}
	disc = addr_div ? ptrauth_blend_discriminator(slot, diversity) : diversity;
	if (key == 0) {
		return ptrauth_sign_unauthenticated(fn, ptrauth_key_asia, disc);
	}
	if (key == 1) {
		return ptrauth_sign_unauthenticated(fn, ptrauth_key_asib, disc);
	}
	if (key == 2) {
		return ptrauth_sign_unauthenticated(fn, ptrauth_key_asda, disc);
	}
	return ptrauth_sign_unauthenticated(fn, ptrauth_key_asdb, disc);
#else
	(void)slot;
	(void)auth;
	(void)key;
	(void)diversity;
	(void)addr_div;
	return fn;
#endif
}

static void
write_slot(void **slot, void *value)
{
	vm_address_t page;
	vm_size_t psz = 16384;

	page = (vm_address_t)slot & ~(vm_address_t)(psz - 1);
	(void)vm_protect(mach_task_self(), page, psz, 0, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
	*slot = value;
	mg_rebind_slots++;
}

static void
rebind_chained_image(const struct mach_header *mh, intptr_t slide)
{
	const struct mach_header_64 *hdr = (const struct mach_header_64 *)mh;
	const uint8_t *cmdp;
	uint32_t i;
	uint32_t dataoff = 0;
	uint32_t datasize = 0;
	const struct dyld_chained_fixups_header *fix;
	const struct dyld_chained_starts_in_image *starts;
	const char *syms;

	if (hdr->magic != MH_MAGIC_64) {
		return;
	}
	cmdp = (const uint8_t *)(hdr + 1);
	for (i = 0; i < hdr->ncmds; i++) {
		const struct load_command *lc = (const struct load_command *)cmdp;
		if (lc->cmd == LC_DYLD_CHAINED_FIXUPS) {
			const struct linkedit_data_command *dc = (const struct linkedit_data_command *)lc;
			dataoff = dc->dataoff;
			datasize = dc->datasize;
		}
		cmdp += lc->cmdsize;
	}
	if (dataoff == 0 || datasize < sizeof(*fix)) {
		return;
	}
	/* dataoff is a file offset; for mapped images use LINKEDIT. Walk segments. */
	{
		const uint8_t *p = (const uint8_t *)(hdr + 1);
		uint64_t linkedit_vm = 0;
		uint64_t linkedit_file = 0;
		uint32_t c;
		for (c = 0; c < hdr->ncmds; c++) {
			const struct load_command *lc = (const struct load_command *)p;
			if (lc->cmd == LC_SEGMENT_64) {
				const struct segment_command_64 *seg = (const struct segment_command_64 *)lc;
				if (strcmp(seg->segname, "__LINKEDIT") == 0) {
					linkedit_vm = seg->vmaddr;
					linkedit_file = seg->fileoff;
				}
			}
			p += lc->cmdsize;
		}
		if (linkedit_vm == 0) {
			return;
		}
		fix = (const struct dyld_chained_fixups_header *)((uintptr_t)slide + linkedit_vm + (dataoff - linkedit_file));
	}
	starts = (const struct dyld_chained_starts_in_image *)((const uint8_t *)fix + fix->starts_offset);
	syms = (const char *)fix + fix->symbols_offset;
	for (i = 0; i < starts->seg_count; i++) {
		uint32_t segoff = starts->seg_info_offset[i];
		const struct dyld_chained_starts_in_segment *seg;
		uint32_t page;
		const uint8_t *segbase;
		if (segoff == 0) {
			continue;
		}
		seg = (const struct dyld_chained_starts_in_segment *)((const uint8_t *)starts + segoff);
		if (seg->pointer_format != DYLD_CHAINED_PTR_64 &&
		    seg->pointer_format != DYLD_CHAINED_PTR_64_OFFSET) {
			continue;
		}
		/* Kernel walk_chain: page = mh + segment_offset. slide+offset misses TEXT vmaddr. */
		segbase = (const uint8_t *)hdr + seg->segment_offset;
		for (page = 0; page < seg->page_count; page++) {
			uint16_t start = seg->page_start[page];
			uint8_t *loc;
			if (start == DYLD_CHAINED_PTR_START_NONE) {
				continue;
			}
			loc = (uint8_t *)segbase + page * seg->page_size + start;
			for (;;) {
				uint16_t next = 0;
				int is_bind = 0;
				uint32_t ordinal = 0;
				int auth = 0;
				int key = 0;
				uint16_t diversity = 0;
				int addr_div = 0;
				uint64_t raw = *(uint64_t *)loc;
				next = (uint16_t)((raw >> 51) & 0xFFF);
				is_bind = (int)((raw >> 63) & 1);
				ordinal = (uint32_t)(raw & 0xFFFFFF);
				if (is_bind && ordinal < fix->imports_count) {
					const char *nm = NULL;
					if (fix->imports_format == DYLD_CHAINED_IMPORT) {
						const struct dyld_chained_import *imp =
						    (const struct dyld_chained_import *)((const uint8_t *)fix + fix->imports_offset);
						nm = syms + imp[ordinal].name_offset;
					} else if (fix->imports_format == DYLD_CHAINED_IMPORT_ADDEND) {
						const struct dyld_chained_import_addend *imp =
						    (const struct dyld_chained_import_addend *)((const uint8_t *)fix + fix->imports_offset);
						nm = syms + imp[ordinal].name_offset;
					} else {
						const struct dyld_chained_import_addend64 *imp =
						    (const struct dyld_chained_import_addend64 *)((const uint8_t *)fix + fix->imports_offset);
						nm = syms + imp[ordinal].name_offset;
					}
					if (name_is_mg(nm)) {
						void *repl = sign_hook_ptr((void *)hook_mg_copy, loc, auth, key, diversity, addr_div);
						write_slot((void **)loc, repl);
					}
				}
				if (next == 0) {
					break;
				}
				loc += (uint32_t)next * 4;
			}
		}
	}
}

static int
mg_image_allowed(const char *image)
{
	if (image == NULL) {
		return 1;
	}
	if (strstr(image, "libredwood-back.dylib") != NULL ||
	    strstr(image, "libredwood-cam.dylib") != NULL) {
		return 0;
	}
	if (strstr(image, "libMobileGestalt") != NULL) {
		return 0;
	}
	return 1;
}

static uintptr_t
strip_fn_ptr(void *p)
{
	uintptr_t v = (uintptr_t)p;

#if __has_feature(ptrauth_calls)
	v = (uintptr_t)ptrauth_strip(p, ptrauth_key_asia);
#endif
	/* Drop PAC/TBI in the top 16 bits, then the low alignment bits. */
	v &= ~(uintptr_t)0xFFFF000000000000ULL;
	return v & ~(uintptr_t)0x0000000000000007ULL;
}

static void
rebind_mg_got(const struct mach_header *mh)
{
	const struct mach_header_64 *hdr = (const struct mach_header_64 *)mh;
	const uint8_t *cmdp;
	uint32_t i;
	uint64_t text_vm = 0;
	uintptr_t want;

	if (hdr->magic != MH_MAGIC_64 || orig_mg_copy == NULL) {
		return;
	}
	want = strip_fn_ptr((void *)orig_mg_copy);
	cmdp = (const uint8_t *)(hdr + 1);
	for (i = 0; i < hdr->ncmds; i++) {
		const struct load_command *lc = (const struct load_command *)cmdp;
		if (lc->cmd == LC_SEGMENT_64) {
			const struct segment_command_64 *seg = (const struct segment_command_64 *)lc;
			if (strcmp(seg->segname, "__TEXT") == 0) {
				text_vm = seg->vmaddr;
			}
		}
		cmdp += lc->cmdsize;
	}
	cmdp = (const uint8_t *)(hdr + 1);
	for (i = 0; i < hdr->ncmds; i++) {
		const struct load_command *lc = (const struct load_command *)cmdp;
		if (lc->cmd == LC_SEGMENT_64) {
			const struct segment_command_64 *seg = (const struct segment_command_64 *)lc;
			int writable = (seg->initprot & VM_PROT_WRITE) != 0;
			int dataish = strncmp(seg->segname, "__DATA", 6) == 0;
			if ((writable || dataish) && seg->vmsize >= 8 && text_vm != 0) {
				uint8_t *base = (uint8_t *)hdr + (seg->vmaddr - text_vm);
				uint64_t off;
				for (off = 0; off + 8 <= seg->vmsize; off += 8) {
					void **slot = (void **)(base + off);
					void *cur = *slot;
					if (cur != NULL && strip_fn_ptr(cur) == want) {
						void *repl = sign_hook_ptr((void *)hook_mg_copy, slot, 0, 0, 0, 0);
						write_slot(slot, repl);
					}
				}
			}
		}
		cmdp += lc->cmdsize;
	}
}

static void
rebind_mg_image(const struct mach_header *mh, intptr_t slide, const char *image)
{
	if (!mg_image_allowed(image)) {
		return;
	}
	rebind_chained_image(mh, slide);
	rebind_mg_got(mh);
}

static void
mg_image_added(const struct mach_header *mh, intptr_t slide)
{
	uint32_t i;
	uint32_t n;

	n = _dyld_image_count();
	for (i = 0; i < n; i++) {
		if (_dyld_get_image_header(i) == mh) {
			rebind_mg_image(mh, slide, _dyld_get_image_name(i));
			return;
		}
	}
	rebind_chained_image(mh, slide);
	rebind_mg_got(mh);
}

static int
cache_extra_missing(CFMutableDictionaryRef extra, CFStringRef key)
{
	CFTypeRef val;

	val = CFDictionaryGetValue(extra, key);
	return cfstring_empty(val);
}

static void
fill_gestalt_cache(void)
{
	const char *path =
	    "/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist";
	FILE *fp;
	long size;
	uint8_t *buf;
	CFDataRef data;
	CFPropertyListRef plist;
	CFMutableDictionaryRef root;
	CFMutableDictionaryRef extra;
	CFDataRef out;
	char line[200];
	int nw;
	int changed;

	if (gestalt_filled) {
		return;
	}
	fp = fopen(path, "rb");
	if (fp == NULL) {
		say("SONGYUAN FIX: exe=SpringBoard gestalt_fill=0 missing\n");
		return;
	}
	if (fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		return;
	}
	size = ftell(fp);
	if (size < 32 || size > 1 << 20) {
		fclose(fp);
		return;
	}
	rewind(fp);
	buf = (uint8_t *)malloc((size_t)size);
	if (buf == NULL || fread(buf, 1, (size_t)size, fp) != (size_t)size) {
		free(buf);
		fclose(fp);
		return;
	}
	fclose(fp);
	data = CFDataCreate(kCFAllocatorDefault, buf, size);
	free(buf);
	if (data == NULL) {
		return;
	}
	plist = CFPropertyListCreateWithData(kCFAllocatorDefault, data,
	    kCFPropertyListMutableContainersAndLeaves, NULL, NULL);
	CFRelease(data);
	if (plist == NULL || CFGetTypeID(plist) != CFDictionaryGetTypeID()) {
		if (plist != NULL) {
			CFRelease(plist);
		}
		say("SONGYUAN FIX: exe=SpringBoard gestalt_fill=0 parse\n");
		return;
	}
	root = (CFMutableDictionaryRef)plist;
	extra = (CFMutableDictionaryRef)CFDictionaryGetValue(root, CFSTR("CacheExtra"));
	if (extra == NULL || CFGetTypeID(extra) != CFDictionaryGetTypeID()) {
		CFRelease(plist);
		say("SONGYUAN FIX: exe=SpringBoard gestalt_fill=0 extra\n");
		return;
	}
	changed = 0;
	if (cache_extra_missing(extra, CFSTR("VasUgeSzVyHdB27g2XpN0g"))) {
		CFDictionarySetValue(extra, CFSTR("VasUgeSzVyHdB27g2XpN0g"), CFSTR("a928b15f"));
		changed = 1;
	}
	if (cache_extra_missing(extra, CFSTR("D0cJ8r7U5zve6uA6QbOiLA"))) {
		CFDictionarySetValue(extra, CFSTR("D0cJ8r7U5zve6uA6QbOiLA"), CFSTR("M098FE"));
		changed = 1;
	}
	if (cache_extra_missing(extra, CFSTR("zHeENZu+wbg7PUprwNwBWg"))) {
		CFDictionarySetValue(extra, CFSTR("zHeENZu+wbg7PUprwNwBWg"), CFSTR("zh-CN"));
		changed = 1;
	}
	if (!changed) {
		CFRelease(plist);
		gestalt_filled = 1;
		say("SONGYUAN FIX: exe=SpringBoard gestalt_fill=1 already\n");
		return;
	}
	out = CFPropertyListCreateData(kCFAllocatorDefault, root, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
	CFRelease(plist);
	if (out == NULL) {
		say("SONGYUAN FIX: exe=SpringBoard gestalt_fill=0 encode\n");
		return;
	}
	fp = fopen(path, "wb");
	if (fp == NULL) {
		CFRelease(out);
		say("SONGYUAN FIX: exe=SpringBoard gestalt_fill=0 write\n");
		return;
	}
	if (fwrite(CFDataGetBytePtr(out), 1, (size_t)CFDataGetLength(out), fp) !=
	    (size_t)CFDataGetLength(out)) {
		fclose(fp);
		CFRelease(out);
		say("SONGYUAN FIX: exe=SpringBoard gestalt_fill=0 short\n");
		return;
	}
	fclose(fp);
	gestalt_filled = 1;
	nw = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=SpringBoard gestalt_fill=1 bytes=%ld\n", (long)CFDataGetLength(out));
	CFRelease(out);
	if (nw > 0) {
		say(line);
	}
}

static void
gestalt_later(void *ctx)
{
	(void)ctx;
	gestalt_filled = 0;
	fill_gestalt_cache();
}

static void
mg_rescan_later(void *ctx)
{
	uint32_t i;
	uint32_t n;
	char line[200];
	int nw;

	(void)ctx;
	n = _dyld_image_count();
	for (i = 0; i < n; i++) {
		rebind_mg_image(_dyld_get_image_header(i), _dyld_get_image_vmaddr_slide(i),
		    _dyld_get_image_name(i));
	}
	nw = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s mg_rescan slots=%d\n",
	    executable_name(), mg_rebind_slots);
	if (nw > 0) {
		say(line);
	}
}

static void
install_mg_fallback(void)
{
	uint32_t i;
	uint32_t n;
	char line[200];
	int nw;
	const char *exe = executable_name();

	if (mg_hook_ready) {
		return;
	}
	resolve_mg_copy();
	n = _dyld_image_count();
	for (i = 0; i < n; i++) {
		rebind_mg_image(_dyld_get_image_header(i), _dyld_get_image_vmaddr_slide(i),
		    _dyld_get_image_name(i));
	}
	_dyld_register_func_for_add_image(mg_image_added);
	mg_hook_ready = 1;
	nw = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s mg_hook=%d slots=%d\n",
	    exe, orig_mg_copy != NULL, mg_rebind_slots);
	if (nw > 0) {
		say(line);
	}
}

static int
camera_exe(const char *exe)
{
	return strcmp(exe, "Camera") == 0 || strcmp(exe, "FaceTime") == 0 ||
	    strcmp(exe, "Measure") == 0 || strcmp(exe, "Magnifier") == 0 ||
	    strcmp(exe, "mediaserverd") == 0 || strcmp(exe, "applecamerad") == 0;
}

static void
av_startrunning(id self, SEL cmd)
{
	char line[160];
	int n;

	(void)self;
	(void)cmd;
	n = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s av_startrunning skip=1\n", executable_name());
	if (n > 0) {
		say(line);
	}
}

static id
cam_prewarm(id self, SEL cmd)
{
	char line[160];
	int n;

	(void)self;
	(void)cmd;
	n = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s cam_prewarm skip=1\n", executable_name());
	if (n > 0) {
		say(line);
	}
	return NULL;
}

static void
av_defaults_skip(id self, SEL cmd, id src)
{
	char line[160];
	int n;

	(void)self;
	(void)cmd;
	(void)src;
	n = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s fig_sources skip=1\n", executable_name());
	if (n > 0) {
		say(line);
	}
}

static void
install_camera_fixes(void)
{
	const char *exe = executable_name();
	Class cls;
	Method method;
	char line[200];
	int n;
	int hooked = 0;

	if (strcmp(exe, "Camera") != 0 && strcmp(exe, "FaceTime") != 0 &&
	    strcmp(exe, "Measure") != 0 && strcmp(exe, "Magnifier") != 0) {
		return;
	}
	(void)dlopen("/System/Library/Frameworks/AVFoundation.framework/AVFoundation", RTLD_NOW);
	cls = objc_getClass("AVCaptureSession");
	if (cls != NULL) {
		method = class_getInstanceMethod(cls, sel_registerName("startRunning"));
		if (method != NULL && orig_av_startrunning == NULL) {
			orig_av_startrunning = (void (*)(id, SEL))method_getImplementation(method);
			method_setImplementation(method, (IMP)av_startrunning);
			hooked++;
		}
	}
	cls = objc_getClass("CAMCaptureEngine");
	if (cls != NULL) {
		method = class_getInstanceMethod(cls, sel_registerName("prewarmedCaptureSession"));
		if (method != NULL && orig_cam_prewarm == NULL) {
			orig_cam_prewarm = (id (*)(id, SEL))method_getImplementation(method);
			method_setImplementation(method, (IMP)cam_prewarm);
			hooked++;
		}
	}
	cls = objc_getClass("AVCaptureProprietaryDefaultsSingleton");
	if (cls != NULL) {
		method = class_getInstanceMethod(cls,
		    sel_registerName("_updateProprietaryDefaultsSource:"));
		if (method != NULL && orig_av_defaults == NULL) {
			orig_av_defaults = (void (*)(id, SEL, id))method_getImplementation(method);
			method_setImplementation(method, (IMP)av_defaults_skip);
			hooked++;
		}
	}
	n = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s camera_hooks=%d\n", exe, hooked);
	if (n > 0) {
		say(line);
	}
}

static void
camera_fixes_later(void *ctx)
{
	(void)ctx;
	install_camera_fixes();
}

static id
software_ci_options_from(id opts)
{
	id dict;
	id key;
	id yes;

	(void)dlopen("/System/Library/Frameworks/CoreImage.framework/CoreImage", RTLD_NOW);
	(void)dlopen("/System/Library/Frameworks/Foundation.framework/Foundation", RTLD_NOW);
	yes = (id)kCFBooleanTrue;
	key = (id)CFSTR("kCIContextUseSoftwareRenderer");
	if (opts != NULL) {
		dict = ((id (*)(id, SEL))objc_msgSend)(opts, sel_registerName("mutableCopy"));
	} else {
		dict = ((id (*)(id, SEL))objc_msgSend)(objc_getClass("NSMutableDictionary"),
		    sel_registerName("dictionary"));
	}
	if (dict != NULL) {
		((void (*)(id, SEL, id, id))objc_msgSend)(dict,
		    sel_registerName("setObject:forKey:"), yes, key);
	}
	return dict;
}

static id
software_ci_options(void)
{
	return software_ci_options_from(NULL);
}

static id
ci_ctx_opts(id self, SEL cmd, id opts)
{
	id sw = software_ci_options_from(opts);
	char line[160];
	int n;

	n = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s ci_software=1\n", executable_name());
	if (n > 0) {
		say(line);
	}
	if (orig_ci_ctx_opts != NULL) {
		return orig_ci_ctx_opts(self, cmd, sw != NULL ? sw : opts);
	}
	return NULL;
}

static id
ci_eagl_opts(id self, SEL cmd, id eagl, id opts)
{
	id sw = software_ci_options_from(opts);

	if (orig_ci_eagl != NULL) {
		return orig_ci_eagl(self, cmd, eagl, sw != NULL ? sw : opts);
	}
	return NULL;
}

static void
bw_prewarm_skip(id self, SEL cmd)
{
	char line[160];
	int n;

	(void)self;
	(void)cmd;
	n = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s fig_preload skip=1\n", executable_name());
	if (n > 0) {
		say(line);
	}
}

static id
icon_ctx_software(id self, SEL cmd)
{
	Class cls;
	char line[160];
	int n;

	(void)self;
	(void)cmd;
	cls = objc_getClass("CIContext");
	n = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s icon_ctx software=1\n", executable_name());
	if (n > 0) {
		say(line);
	}
	if (cls != NULL) {
		return ((id (*)(Class, SEL, id))objc_msgSend)(cls,
		    sel_registerName("contextWithOptions:"), software_ci_options());
	}
	if (orig_icon_ctx != NULL) {
		return orig_icon_ctx(self, cmd);
	}
	return NULL;
}

static void
install_gl_fixes(void)
{
	const char *exe = executable_name();
	Class cls;
	Method method;
	char line[200];
	int n;
	int hooked = 0;

	if (strcmp(exe, "mediaserverd") != 0 && strcmp(exe, "Preferences") != 0 &&
	    strcmp(exe, "Camera") != 0 && strcmp(exe, "Measure") != 0 &&
	    strcmp(exe, "Magnifier") != 0) {
		return;
	}
	(void)dlopen("/System/Library/Frameworks/CoreImage.framework/CoreImage", RTLD_NOW);
	cls = objc_getClass("CIContext");
	if (cls != NULL) {
		method = class_getClassMethod(cls, sel_registerName("contextWithOptions:"));
		if (method != NULL && orig_ci_ctx_opts == NULL) {
			orig_ci_ctx_opts = (id (*)(id, SEL, id))method_getImplementation(method);
			method_setImplementation(method, (IMP)ci_ctx_opts);
			hooked++;
		}
		method = class_getClassMethod(cls,
		    sel_registerName("internalContextWithEAGLContext:options:"));
		if (method != NULL && orig_ci_eagl == NULL) {
			orig_ci_eagl = (id (*)(id, SEL, id, id))method_getImplementation(method);
			method_setImplementation(method, (IMP)ci_eagl_opts);
			hooked++;
		}
	}
	if (strcmp(exe, "mediaserverd") == 0) {
		(void)dlopen("/System/Library/PrivateFrameworks/CMCapture.framework/CMCapture",
		    RTLD_NOW | RTLD_GLOBAL);
		cls = objc_getClass("BWCoreImageFilterRenderer");
		if (cls != NULL) {
			method = class_getClassMethod(cls,
			    sel_registerName("_prewarmCoreImagePortraitFilterV1"));
			if (method != NULL && orig_bw_prewarm == NULL) {
				orig_bw_prewarm = (void (*)(id, SEL))method_getImplementation(method);
				method_setImplementation(method, (IMP)bw_prewarm_skip);
				hooked++;
			}
		}
	}
	if (strcmp(exe, "Preferences") == 0) {
		cls = objc_getClass("CIContext");
		if (cls != NULL) {
			method = class_getClassMethod(cls,
			    sel_registerName("_MI_sharedIconCompositorContext"));
			if (method != NULL && orig_icon_ctx == NULL) {
				orig_icon_ctx = (id (*)(id, SEL))method_getImplementation(method);
				method_setImplementation(method, (IMP)icon_ctx_software);
				hooked++;
			}
		}
	}
	n = snprintf(line, sizeof(line),
	    "SONGYUAN FIX: exe=%s gl_hooks=%d ci=%d eagl=%d bw=%d\n",
	    exe, hooked, orig_ci_ctx_opts != NULL, orig_ci_eagl != NULL,
	    orig_bw_prewarm != NULL);
	if (n > 0) {
		say(line);
	}
}

static void
gl_fixes_later(void *ctx)
{
	(void)ctx;
	install_gl_fixes();
}

static void
install_app_fixes(void)
{
	const char *exe = executable_name();
	Class cls;
	Method method;
	char line[240];
	int n;

	if (app_fixed) {
		return;
	}
	if (strcmp(exe, "Music") == 0 || strcmp(exe, "MusicWidgets") == 0 ||
	    strcmp(exe, "Podcasts") == 0) {
		(void)dlopen("/System/Library/Frameworks/MediaPlayer.framework/MediaPlayer",
		    RTLD_NOW);
		cls = objc_getClass("MPMediaLibrary");
		if (cls == NULL) {
			return;
		}
		method = class_getClassMethod(cls, sel_registerName("authorizationStatus"));
		if (method != NULL && orig_music_auth == NULL) {
			orig_music_auth = (unsigned long (*)(id, SEL))method_getImplementation(method);
			method_setImplementation(method, (IMP)music_auth);
		}
		method = class_getInstanceMethod(cls, sel_registerName("databasePath"));
		if (method != NULL && orig_music_dbpath == NULL) {
			orig_music_dbpath = (id (*)(id, SEL))method_getImplementation(method);
			method_setImplementation(method, (IMP)music_dbpath);
		}
		n = snprintf(line, sizeof(line),
		    "SONGYUAN FIX: exe=%s music_auth=3 dbpath_fallback=1\n", exe);
		if (n > 0) {
			say(line);
		}
		app_fixed = orig_music_auth != NULL && orig_music_dbpath != NULL;
		return;
	}
	if (strcmp(exe, "MobileSlideShow") == 0 || strcmp(exe, "Photos") == 0 ||
	    strcmp(exe, "PhotosFileProvider") == 0) {
		(void)dlopen("/System/Library/Frameworks/Photos.framework/Photos", RTLD_NOW);
		(void)dlopen("/System/Library/PrivateFrameworks/PhotosUICore.framework/PhotosUICore",
		    RTLD_NOW);
		(void)dlopen("/System/Library/PrivateFrameworks/PhotoLibraryServices.framework/PhotoLibraryServices",
		    RTLD_NOW);
		cls = objc_getClass("PHPhotoLibrary");
		if (cls != NULL) {
			method = class_getClassMethod(cls, sel_registerName("px_appPhotoLibrary"));
			if (method != NULL && orig_px_app_library == NULL) {
				orig_px_app_library = (id (*)(id, SEL))method_getImplementation(method);
				method_setImplementation(method, (IMP)px_app_library);
			}
		}
		cls = objc_getClass("PLPhotoLibraryPathManager");
		if (cls != NULL) {
			method = class_getInstanceMethod(cls,
			    sel_registerName("searchIndexManagerDatabaseDirectory"));
			if (method != NULL && orig_search_dir == NULL) {
				orig_search_dir = (id (*)(id, SEL))method_getImplementation(method);
				method_setImplementation(method, (IMP)search_dir);
			}
		}
		cls = objc_getClass("PXSearchHistoryManager");
		if (cls != NULL) {
			method = class_getInstanceMethod(cls, sel_registerName("_recentSearchesFileURL"));
			if (method != NULL && orig_recent_url == NULL) {
				orig_recent_url = (id (*)(id, SEL))method_getImplementation(method);
				method_setImplementation(method, (IMP)recent_url);
			}
		}
		(void)hook_ulong_method("PXPhotosDataSource", "numberOfSections",
		    photos_sections, &orig_photos_sections);
		(void)hook_ulong_method("PXPhotoKitAssetsDataSource", "numberOfSections",
		    photokit_sections, &orig_photokit_sections);
		(void)hook_items_method("PXPhotosDataSource", "numberOfItemsInSection:",
		    photos_items, &orig_photos_items);
		(void)hook_items_method("PXPhotoKitAssetsDataSource", "numberOfItemsInSection:",
		    photokit_items, &orig_photokit_items);
		(void)hook_bool_method("PXPhotosDataSource", "isEmpty",
		    photos_empty, &orig_photos_empty);
		(void)hook_bool_method("PXPhotoKitAssetsDataSource", "isEmpty",
		    photokit_empty, &orig_photokit_empty);
		(void)hook_id_section_method("PXPhotosDataSource", "assetCollectionForSection:",
		    photos_collection, &orig_photos_collection);
		(void)hook_id_section_method("PXPhotoKitAssetsDataSource", "assetCollectionForSection:",
		    photokit_collection, &orig_photokit_collection);
		if (orig_px_app_library == NULL && orig_search_dir == NULL && orig_recent_url == NULL &&
		    orig_photos_sections == NULL && orig_photokit_sections == NULL) {
			return;
		}
		n = snprintf(line, sizeof(line),
		    "SONGYUAN FIX: exe=%s photos_library_fallback=%d search_fallback=%d search_url=%d photos_sections=%d photokit_sections=%d photos_empty=%d photos_items=%d\n",
		    exe, orig_px_app_library != NULL, orig_search_dir != NULL, orig_recent_url != NULL,
		    orig_photos_sections != NULL, orig_photokit_sections != NULL,
		    orig_photos_empty != NULL, orig_photos_items != NULL);
		if (n > 0) {
			say(line);
		}
		app_fixed = orig_px_app_library != NULL && orig_search_dir != NULL &&
		    orig_recent_url != NULL && orig_photos_sections != NULL &&
		    orig_photokit_sections != NULL && orig_photos_empty != NULL &&
		    orig_photos_items != NULL;
		return;
	}
	if (strcmp(exe, "SpringBoard") == 0) {
		fill_gestalt_cache();
		dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 2LL * NSEC_PER_SEC),
		    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0),
		    NULL, mg_rescan_later);
		dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 8LL * NSEC_PER_SEC),
		    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0),
		    NULL, gestalt_later);
		dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 20LL * NSEC_PER_SEC),
		    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0),
		    NULL, gestalt_later);
		dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 40LL * NSEC_PER_SEC),
		    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0),
		    NULL, gestalt_later);
		app_fixed = 1;
		return;
	}
	if (strcmp(exe, "Preferences") == 0 || strcmp(exe, "lockdownd") == 0) {
		if (strcmp(exe, "Preferences") == 0 || strcmp(exe, "lockdownd") == 0) {
			dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 2LL * NSEC_PER_SEC),
			    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0),
			    NULL, mg_rescan_later);
		}
		if (strcmp(exe, "Preferences") == 0) {
			(void)dlopen("/System/Library/Frameworks/MediaPlayer.framework/MediaPlayer",
			    RTLD_NOW);
			cls = objc_getClass("MPMediaLibrary");
			if (cls != NULL) {
				method = class_getClassMethod(cls, sel_registerName("authorizationStatus"));
				if (method != NULL && orig_music_auth == NULL) {
					orig_music_auth = (unsigned long (*)(id, SEL))method_getImplementation(method);
					method_setImplementation(method, (IMP)music_auth);
				}
				method = class_getInstanceMethod(cls, sel_registerName("databasePath"));
				if (method != NULL && orig_music_dbpath == NULL) {
					orig_music_dbpath = (id (*)(id, SEL))method_getImplementation(method);
					method_setImplementation(method, (IMP)music_dbpath);
				}
				n = snprintf(line, sizeof(line),
				    "SONGYUAN FIX: exe=Preferences music_auth=3 dbpath_fallback=1\n");
				if (n > 0) {
					say(line);
				}
			}
			gestalt_filled = 0;
			fill_gestalt_cache();
		}
		CFTypeRef serial;
		CFTypeRef model;
		CFTypeRef region;
		CFTypeRef ioreg_serial;
		CFTypeRef ioreg_model;
		io_service_t platform;
		char serial_buf[64];
		char model_buf[64];
		char region_buf[64];
		char ioreg_buf[64];
		char model_ioreg_buf[64];

		serial_buf[0] = 0;
		model_buf[0] = 0;
		region_buf[0] = 0;
		ioreg_buf[0] = 0;
		model_ioreg_buf[0] = 0;
		serial = copy_mg_answer(CFSTR("SerialNumber"));
		model = copy_mg_answer(CFSTR("ModelNumber"));
		region = copy_mg_answer(CFSTR("RegionInfo"));
		platform = IOServiceGetMatchingService(0, IOServiceMatching("IOPlatformExpertDevice"));
		ioreg_serial = NULL;
		ioreg_model = NULL;
		if (platform != 0) {
			ioreg_serial = IORegistryEntryCreateCFProperty(platform,
			    CFSTR("IOPlatformSerialNumber"), kCFAllocatorDefault, 0);
			ioreg_model = IORegistryEntryCreateCFProperty(platform,
			    CFSTR("model-number"), kCFAllocatorDefault, 0);
			IOObjectRelease(platform);
		}
		if (serial != NULL && CFGetTypeID(serial) == CFStringGetTypeID()) {
			CFStringGetCString((CFStringRef)serial, serial_buf, sizeof(serial_buf), kCFStringEncodingUTF8);
		}
		if (model != NULL && CFGetTypeID(model) == CFStringGetTypeID()) {
			CFStringGetCString((CFStringRef)model, model_buf, sizeof(model_buf), kCFStringEncodingUTF8);
		}
		if (region != NULL && CFGetTypeID(region) == CFStringGetTypeID()) {
			CFStringGetCString((CFStringRef)region, region_buf, sizeof(region_buf), kCFStringEncodingUTF8);
		}
		if (ioreg_serial != NULL && CFGetTypeID(ioreg_serial) == CFStringGetTypeID()) {
			CFStringGetCString((CFStringRef)ioreg_serial, ioreg_buf, sizeof(ioreg_buf), kCFStringEncodingUTF8);
		}
		if (ioreg_model != NULL) {
			CFTypeRef model_text = copy_cf_as_string(ioreg_model);
			if (model_text != NULL && CFGetTypeID(model_text) == CFStringGetTypeID()) {
				CFStringGetCString((CFStringRef)model_text, model_ioreg_buf, sizeof(model_ioreg_buf), kCFStringEncodingUTF8);
			}
			if (model_text != NULL) {
				CFRelease(model_text);
			}
		}
		n = snprintf(line, sizeof(line),
		    "SONGYUAN FIX: exe=%s serial=%s model=%s region=%s ioreg=%s model_ioreg=%s\n",
		    exe,
		    serial_buf, model_buf, region_buf, ioreg_buf, model_ioreg_buf);
		if (n > 0) {
			say(line);
		}
		if (serial != NULL) {
			CFRelease(serial);
		}
		if (model != NULL) {
			CFRelease(model);
		}
		if (region != NULL) {
			CFRelease(region);
		}
		if (ioreg_serial != NULL) {
			CFRelease(ioreg_serial);
		}
		if (ioreg_model != NULL) {
			CFRelease(ioreg_model);
		}
		app_fixed = 1;
		return;
	}
	app_fixed = 1;
}

static void
probe_a(void)
{
	const char *exe = executable_name();
	const char *env;
	struct passwd *pw;
	struct stat st;
	char line[240];
	int n;
	int db_ok;
	int passwd_ok;
	io_service_t res;
	CFTypeRef prop;
	int ioresources;
	int applecamerad;

	if (!probe_wanted(exe)) {
		return;
	}
	env = getenv("IPHONE_SHARED_RESOURCES_DIRECTORY");
	n = snprintf(line, sizeof(line), "SONGYUAN PROBE_A: exe=%s env=%s\n",
	    exe, env != NULL ? env : "NULL");
	if (n > 0) {
		say(line);
	}
	pw = getpwuid(501);
	n = snprintf(line, sizeof(line), "SONGYUAN PROBE_A: exe=%s pw501=%s dir=%s\n",
	    exe,
	    (pw != NULL && pw->pw_name != NULL) ? pw->pw_name : "NULL",
	    (pw != NULL && pw->pw_dir != NULL) ? pw->pw_dir : "NULL");
	if (n > 0) {
		say(line);
	}
	db_ok = stat("/var/mobile/Media/iTunes_Control/iTunes/MediaLibrary.sqlitedb", &st) == 0;
	passwd_ok = stat("/private/etc/passwd", &st) == 0;
	n = snprintf(line, sizeof(line), "SONGYUAN PROBE_A: exe=%s db=%d passwd=%d\n",
	    exe, db_ok, passwd_ok);
	if (n > 0) {
		say(line);
	}
	if (strcmp(exe, "Camera") != 0 && strcmp(exe, "FaceTime") != 0 &&
	    strcmp(exe, "Measure") != 0 && strcmp(exe, "Magnifier") != 0) {
		return;
	}
	res = IOServiceGetMatchingService(0, IOServiceMatching("IOResources"));
	ioresources = res != 0;
	applecamerad = 0;
	if (res != 0) {
		prop = IORegistryEntryCreateCFProperty(res, CFSTR("applecamerad"), kCFAllocatorDefault, 0);
		if (prop != NULL) {
			applecamerad = (CFGetTypeID(prop) == CFBooleanGetTypeID() && CFBooleanGetValue((CFBooleanRef)prop)) ? 1 : 2;
			CFRelease(prop);
		}
		IOObjectRelease(res);
	}
	n = snprintf(line, sizeof(line), "SONGYUAN PROBE_A: exe=%s ioresources=%d applecamerad=%d\n",
	    exe, ioresources, applecamerad);
	if (n > 0) {
		say(line);
	}
}

__attribute__((constructor))
static void
start(void)
{
	const char *exe = executable_name();

	ensure_shared_env();
	resolve_mg_copy();
	if (strcmp(exe, "Preferences") == 0 || strcmp(exe, "lockdownd") == 0 ||
	    strcmp(exe, "SpringBoard") == 0) {
		install_storage_fixes();
	}
	if (!camera_exe(exe)) {
		install_mg_fallback();
		install_app_fixes();
		photos_probe_now();
	} else {
		install_camera_fixes();
		install_gl_fixes();
		dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 1LL * NSEC_PER_SEC),
		    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0),
		    NULL, camera_fixes_later);
		dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 1LL * NSEC_PER_SEC),
		    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0),
		    NULL, gl_fixes_later);
	}
	if (strcmp(exe, "Preferences") == 0) {
		install_gl_fixes();
		dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 1LL * NSEC_PER_SEC),
		    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0),
		    NULL, gl_fixes_later);
	}
	probe_a();
	if (probe_wanted(exe) || strcmp(exe, "MobileSlideShow") == 0) {
		dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 4LL * NSEC_PER_SEC),
		    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0),
		    NULL, probe_later);
	}
	install_swizzle(NULL, 0);
}
