// SPDX-License-Identifier: GPL-2.0-only
#ifndef ASSERT_H
#define ASSERT_H
void assert_failed(const char *what) __attribute__((noreturn));
#define assert(x) ((x) ? (void)0 : assert_failed(#x))
#endif
