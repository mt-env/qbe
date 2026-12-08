#include "all.h"

/**
 * program: array of function pointers
 * opt: setting of what inline heuristic to use
 *
 * performs all necessary inlining
 */
void inline_program(Fn **program, InlineOpt opt) {
  switch (opt) {
  case InlineNone:
    return;
  case InlineAll:
    // TODO
    return;
  case InlineSome:
    // TODO
    return;
  };
}
