#ifndef ULIB_UACTIVATION_H
#define ULIB_UACTIVATION_H

#include "base/uchan.h"

#ifdef __cplusplus
extern "C" {
#endif

// uactivation -- handing the right to take the keyboard to the program
// this one starts, when this one exits first: xdg-activation's token, in
// the environment under its name.
//
// FOR A LAUNCHER THAT EXITS, AND ONLY FOR ONE. The compositor lets a new
// window take the focus when a live parent has it (toywm's
// wm_attention.c), so a program that stays needs none of this -- and a
// token would let a slow start take the keyboard back after the person
// had moved on. An exited launcher's child belongs to init, which names
// nobody.
//
// A program with a uapp calls ui/uapp.h's uapp_hand_over(): one
// compositor connection per process.

#define UACTIVATION_ENV "XDG_ACTIVATION_TOKEN"

// Asks the compositor for a token and puts it in this process's
// environment, which the next program it starts inherits. `c` is an open
// connection, or NULL to open one for the question. 1 with a token; 0
// refused or with no desktop, and the environment is left as it was.
int uactivation_export(struct uchan_client *c);

// Spends the token this process was started with, if any, and takes it out
// of the environment. libui does it as it connects, before the first window.
void uactivation_redeem(struct uchan_client *c);

#ifdef __cplusplus
}
#endif

#endif
