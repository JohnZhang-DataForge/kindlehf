#ifndef KINDLEHF_VIRTUAL_FBINK_WRAPPER_H
#define KINDLEHF_VIRTUAL_FBINK_WRAPPER_H
/* Use the pinned upstream FBInk ABI declarations, but link the virtual
 * implementation in fbink_stub.c instead of touching a real Kindle device. */
#include_next <fbink.h>
#endif
