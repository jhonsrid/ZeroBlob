#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run on the Pi, in Linux: does OpenGL use the 3D core? Needs nothing but what the desktop has installed.

    python3 check-3d.py
"""
import ctypes
import glob
import os
import sys
from ctypes import c_char_p, c_float, c_int, c_uint, c_void_p

nodes = glob.glob("/dev/dri/renderD*")
if not nodes:
    sys.exit("There's no /dev/dri/renderD*: Linux's driver for the 3D core isn't running.")
if not any(os.access(n, os.R_OK | os.W_OK) for n in nodes):
    sys.exit("You're not allowed to use the 3D core. Try again with sudo.")
try:
    egl, gl = ctypes.CDLL("libEGL.so.1"), ctypes.CDLL("libGLESv2.so.2")
except OSError as e:
    sys.exit(f"OpenGL isn't installed: {e}")

def function(library, name, result, *arguments):
    f = getattr(library, name)
    f.restype, f.argtypes = result, arguments
    return f

def need(ok, what):
    if not ok:
        sys.exit(f"{what} failed (EGL error {function(egl, 'eglGetError', c_int)():#x})")
    return ok

SURFACELESS_MESA, ES_API, NONE = 0x31DD, 0x30A0, 0x3038
display = need(function(egl, "eglGetPlatformDisplay", c_void_p, c_uint, c_void_p, c_void_p)(SURFACELESS_MESA, None, None),
               "eglGetPlatformDisplay")
need(function(egl, "eglInitialize", c_uint, c_void_p, c_void_p, c_void_p)(display, None, None), "eglInitialize")
need(function(egl, "eglBindAPI", c_uint, c_uint)(ES_API), "eglBindAPI")
# Any surface, OpenGL ES 2
wanted = (c_int * 5)(0x3033, 0, 0x3040, 4, NONE)
config, count = c_void_p(), c_int()
need(function(egl, "eglChooseConfig", c_uint, c_void_p, c_void_p, c_void_p, c_int, c_void_p)(
    display, wanted, ctypes.byref(config), 1, ctypes.byref(count)) and count.value, "eglChooseConfig")
context = need(function(egl, "eglCreateContext", c_void_p, c_void_p, c_void_p, c_void_p, c_void_p)(
    display, config, None, (c_int * 3)(0x3098, 2, NONE)), "eglCreateContext")
need(function(egl, "eglMakeCurrent", c_uint, c_void_p, c_void_p, c_void_p, c_void_p)(display, None, None, context),
     "eglMakeCurrent")
renderer = (function(gl, "glGetString", c_char_p, c_uint)(0x1F01) or b"?").decode()
print("Renderer:", renderer)

# Have it draw something: fill a small picture, and read it back.
FRAMEBUFFER, RENDERBUFFER = 0x8D40, 0x8D41
name = c_uint()
function(gl, "glGenRenderbuffers", None, c_int, c_void_p)(1, ctypes.byref(name))
function(gl, "glBindRenderbuffer", None, c_uint, c_uint)(RENDERBUFFER, name)
function(gl, "glRenderbufferStorage", None, c_uint, c_uint, c_int, c_int)(RENDERBUFFER, 0x8D62, 64, 64)     # RGB565
picture = c_uint()
function(gl, "glGenFramebuffers", None, c_int, c_void_p)(1, ctypes.byref(picture))
function(gl, "glBindFramebuffer", None, c_uint, c_uint)(FRAMEBUFFER, picture)
function(gl, "glFramebufferRenderbuffer", None, c_uint, c_uint, c_uint, c_uint)(FRAMEBUFFER, 0x8CE0, RENDERBUFFER, name)
function(gl, "glClearColor", None, c_float, c_float, c_float, c_float)(1, 0, 1, 1)
function(gl, "glClear", None, c_uint)(0x4000)
pixels = (ctypes.c_ubyte * (64 * 64 * 4))()
function(gl, "glReadPixels", None, c_int, c_int, c_int, c_int, c_uint, c_uint, c_void_p)(0, 0, 64, 64, 0x1908, 0x1401, pixels)
drawn = bytes(pixels) == b"\xff\x00\xff\xff" * (64 * 64)
print("Drawing:", "right" if drawn else f"wrong ({bytes(pixels[:4]).hex()})")
if "VC4" not in renderer:
    print("The processor is doing the drawing, not the 3D core.")
elif drawn:
    print("The 3D core works.")
