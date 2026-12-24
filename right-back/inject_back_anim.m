#import <objc/message.h>
#import <objc/runtime.h>

typedef struct {
	double x, y, w, h;
} rb_rect;

static void
set_frame(id view, rb_rect rect)
{
	void (*fn)(id, SEL, rb_rect) = (void (*)(id, SEL, rb_rect))objc_msgSend;

	fn(view, sel_registerName("setFrame:"), rect);
}

void
rb_animate(id ctx, id from, id to, id container, rb_rect off)
{
	void (*insert)(id, SEL, id, id) = (void (*)(id, SEL, id, id))objc_msgSend;
	void (*run)(Class, SEL, double, double, unsigned long, void (^)(void), void (^)(signed char)) =
	    (void (*)(Class, SEL, double, double, unsigned long, void (^)(void), void (^)(signed char)))objc_msgSend;

	insert(container, sel_registerName("insertSubview:belowSubview:"), to, from);
	run(objc_getClass("UIView"),
	    sel_registerName("animateWithDuration:delay:options:animations:completion:"),
	    0.35, 0, 0,
	    ^{
		    set_frame(from, off);
	    },
	    ^(signed char finished) {
		    signed char cancelled;

		    (void)finished;
		    cancelled = ((signed char (*)(id, SEL))objc_msgSend)(ctx, sel_registerName("transitionWasCancelled"));
		    ((void (*)(id, SEL, signed char))objc_msgSend)(ctx, sel_registerName("completeTransition:"),
		        (signed char)!cancelled);
	    });
}
