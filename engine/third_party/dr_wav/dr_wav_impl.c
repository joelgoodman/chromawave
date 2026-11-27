/* The one translation unit that compiles dr_wav's implementation. Files are
   handed to dr_wav as memory buffers, so its stdio layer is disabled. */
#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#include "dr_wav.h"
