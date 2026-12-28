#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <pwd.h>
#include <stdint.h>
#include <sys/stat.h>
#include <mach-o/dyld.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern kern_return_t bootstrap_look_up(mach_port_t, const char *, mach_port_t *);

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
static int swizzled;
static int app_fixed;
static unsigned long (*orig_music_auth)(id, SEL);
static id (*orig_music_dbpath)(id, SEL);
static id (*orig_px_app_library)(id, SEL);
static id (*orig_search_dir)(id, SEL);
static id (*orig_recent_url)(id, SEL);
static unsigned long (*orig_photos_sections)(id, SEL);
static unsigned long (*orig_photokit_sections)(id, SEL);
static int photos_call_prints;
static CFTypeRef (*orig_mg_copy)(CFStringRef);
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
	install_app_fixes();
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
	out = n == 1 ? n : 1;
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

static CFTypeRef
copy_mg_answer(CFStringRef key)
{
	if (orig_mg_copy == NULL) {
		void *handle = dlopen("/usr/lib/libMobileGestalt.dylib", RTLD_NOW);
		if (handle != NULL) {
			orig_mg_copy = (CFTypeRef (*)(CFStringRef))dlsym(handle, "MGCopyAnswer");
		}
		if (orig_mg_copy == NULL) {
			orig_mg_copy = (CFTypeRef (*)(CFStringRef))dlsym(RTLD_DEFAULT, "MGCopyAnswer");
		}
	}
	if (orig_mg_copy == NULL || key == NULL) {
		return NULL;
	}
	return orig_mg_copy(key);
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
		if (orig_px_app_library == NULL && orig_search_dir == NULL && orig_recent_url == NULL &&
		    orig_photos_sections == NULL && orig_photokit_sections == NULL) {
			return;
		}
		n = snprintf(line, sizeof(line),
		    "SONGYUAN FIX: exe=%s photos_library_fallback=%d search_fallback=%d search_url=%d photos_sections=%d photokit_sections=%d\n",
		    exe, orig_px_app_library != NULL, orig_search_dir != NULL, orig_recent_url != NULL,
		    orig_photos_sections != NULL, orig_photokit_sections != NULL);
		if (n > 0) {
			say(line);
		}
		app_fixed = orig_px_app_library != NULL && orig_search_dir != NULL &&
		    orig_recent_url != NULL && orig_photos_sections != NULL &&
		    orig_photokit_sections != NULL;
		return;
	}
	if (strcmp(exe, "Preferences") == 0) {
		CFTypeRef serial;
		CFTypeRef model;
		CFTypeRef region;
		CFTypeRef ioreg_serial;
		io_service_t platform;
		char serial_buf[64];
		char model_buf[64];
		char region_buf[64];
		char ioreg_buf[64];

		serial_buf[0] = 0;
		model_buf[0] = 0;
		region_buf[0] = 0;
		ioreg_buf[0] = 0;
		serial = copy_mg_answer(CFSTR("SerialNumber"));
		model = copy_mg_answer(CFSTR("ModelNumber"));
		region = copy_mg_answer(CFSTR("RegionInfo"));
		platform = IOServiceGetMatchingService(0, IOServiceMatching("IOPlatformExpertDevice"));
		ioreg_serial = NULL;
		if (platform != 0) {
			ioreg_serial = IORegistryEntryCreateCFProperty(platform,
			    CFSTR("IOPlatformSerialNumber"), kCFAllocatorDefault, 0);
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
		n = snprintf(line, sizeof(line),
		    "SONGYUAN FIX: exe=Preferences serial=%s model=%s region=%s ioreg=%s\n",
		    serial_buf, model_buf, region_buf, ioreg_buf);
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
	install_app_fixes();
	photos_probe_now();
	probe_a();
	if (probe_wanted(exe) || strcmp(exe, "MobileSlideShow") == 0) {
		dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 4LL * NSEC_PER_SEC),
		    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0),
		    NULL, probe_later);
	}
	install_swizzle(NULL, 0);
}
