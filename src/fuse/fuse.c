// Fuse's main() is compiled (renamed below) but never called. Under UI_NULL
// it runs the unit tests on --unittests, which this core does not build:
// pull in the header first so its include guard holds, then stand the call
// in with a constant so no platform's linker has to resolve it.
#include <unittests/unittests.h>
#define unittests_run() 0

// Rename fuse_init and fuse_end so we can call them

#define fuse_init fuse_init_static
#define fuse_end fuse_end_static
#define main main_ignore
#include <fuse/fuse.c>
#undef fuse_init
#undef fuse_end
#undef main

int fuse_init(int argc, char** argv)
{
   return fuse_init_static(argc, argv);
}

int fuse_end(void)
{
  return fuse_end_static();
}
