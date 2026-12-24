#include <fcntl.h>
#include <mach-o/dyld.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct rb_rect_s {
	double x, y, w, h;
};

extern void objc_msgSend_stret(void);
extern void objc_addLoadImageFunc(void (*func)(const struct mach_header *));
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
static int swizzled;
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
	struct rb_rect_s rect;
	void (*fn)(struct rb_rect_s *, id, SEL, id) =
	    (void (*)(struct rb_rect_s *, id, SEL, id))objc_msgSend_stret;

	fn(&rect, obj, sel_registerName(name), arg);
	return rect;
}

static struct rb_rect_s
frame_of(id view)
{
	struct rb_rect_s rect;
	void (*fn)(struct rb_rect_s *, id, SEL) =
	    (void (*)(struct rb_rect_s *, id, SEL))objc_msgSend_stret;

	fn(&rect, view, sel_registerName("frame"));
	return rect;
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
	objc_setAssociatedObject(nav, &k_state, st, OBJC_ASSOCIATION_ASSIGN);
	objc_setAssociatedObject(st->proxy, &k_state, st, OBJC_ASSOCIATION_ASSIGN);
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
install_swizzle(const struct mach_header *header)
{
	Class view_class, nav_class;
	Method appear, set_delegate_method;
	char line[160];
	int n;

	(void)header;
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

__attribute__((constructor))
static void
start(void)
{
	objc_addLoadImageFunc(install_swizzle);
	install_swizzle(NULL);
}
