// Private Cocoa ABI for the C macOS host. No SDK headers or link-time frameworks.
#ifndef PIPE_MACOS_OBJC_H
#define PIPE_MACOS_OBJC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void *Obj;
typedef struct objc_selector *Sel;
typedef struct objc_class *Class;
typedef struct objc_protocol Protocol;
typedef void (*Imp)(void);

#if defined(__aarch64__)
typedef bool MacBool;
#define MAC_BOOL_ENCODING "B"
#else
typedef signed char MacBool;
#define MAC_BOOL_ENCODING "c"
#endif

typedef unsigned long MacUInt;
typedef long MacInt;
typedef struct { double x, y; } MacPoint;
typedef struct { double width, height; } MacSize;
typedef struct { MacPoint origin; MacSize size; } MacRect;
typedef struct { MacUInt location, length; } MacRange;

typedef struct {
    void *library;
    void (*send)(void);
#if defined(__x86_64__)
    void (*send_stret)(void);
#endif
    Sel (*selector)(const char *);
    Class (*get_class)(const char *);
    Class (*allocate_class)(Class, const char *, size_t);
    void (*register_class)(Class);
    MacBool (*add_method)(Class, Sel, Imp, const char *);
    Protocol *(*get_protocol)(const char *);
    MacBool (*add_protocol)(Class, Protocol *);
    void *(*pool_push)(void);
    void (*pool_pop)(void *);
} MacObjC;

extern MacObjC cocoa;

#define SEND(ret, types, obj, selector_name, ...) \
    ((ret (*) types)cocoa.send)((obj), cocoa.selector(selector_name), ##__VA_ARGS__)
#define GET(ret, obj, name) SEND(ret, (Obj, Sel), obj, name)
#define PUT(type, obj, name, value) SEND(void, (Obj, Sel, type), obj, name, value)
#define CLASS(name) ((Obj)cocoa.get_class(name))
#define ACTION(obj, name) GET(void, obj, name)

#if defined(__x86_64__)
#define RECT(out, types, obj, name, ...) \
    ((void (*) types)cocoa.send_stret)(&(out), (obj), cocoa.selector(name), ##__VA_ARGS__)
#define RECT0(out, obj, name) RECT(out, (MacRect *, Obj, Sel), obj, name)
#define RECT1(out, obj, name, value) RECT(out, (MacRect *, Obj, Sel, MacRect), obj, name, value)
#else
#define RECT0(out, obj, name) ((out) = GET(MacRect, obj, name))
#define RECT1(out, obj, name, value) ((out) = SEND(MacRect, (Obj, Sel, MacRect), obj, name, value))
#endif

#endif
