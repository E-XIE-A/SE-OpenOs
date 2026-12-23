/* A small C library for programs: #include "lib/tool.h" and use what you need. Everything is
 * static inline, so a program contains only the parts it calls. Nothing here uses floating point.
 *
 *   tool_str.h   strings, memory, numbers         tool_args.h  splitting and quoting arguments
 *   tool_fmt.h   printf-style formatting          tool_path.h  building absolute paths
 *   tool_heap.h  allocate and free, with checks   tool_walk.h  walking through directories
 *   tool_io.h    buffered input and output        tool_match.h simple patterns
 *   tool_line.h  lines and files of any length    tool_sort.h  sorting
 *   tool_addon.h which add-ons are switched on
 *
 * A program's main ends with "return tool_done(status);", which writes out what is buffered. */
#ifndef OPENOS_TOOL_H
#define OPENOS_TOOL_H
#include "../openos.h"
#include "tool_str.h"
#include "tool_fmt.h"
#include "tool_io.h"
#include "tool_heap.h"
#include "tool_line.h"
#include "tool_args.h"
#include "tool_path.h"
#include "tool_walk.h"
#include "tool_match.h"
#include "tool_sort.h"
#include "tool_addon.h"
#endif
