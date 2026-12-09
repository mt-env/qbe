#include "all.h"

#define INLINE_CONSTANT_ARGUMENT_THRESHOLD 1
#define INLINE_SMALL_CALLEE_SIZE 32
#define INLINE_RESULT_SIZE_LIMIT 256

typedef struct {
  uint incoming_sites;
  uint outgoing_calls;
} CallStats;

typedef int (*InlineHeuristic)(Fn *caller, Fn *callee, Ins *argument,
                               Ins *call, CallStats callee_stats);

// returns an n x n matrix of chars, where call_graph[i][j] == 1 if function i
// calls function j
static char *make_call_graph(Fn **funcs, uint num_funcs, CallStats *call_stats);

// fills in the call graph for a single function
static void callgraph_from_fn(Fn **funcs, uint num_funcs, uint fn_id,
                              char *call_graph, CallStats *call_stats);

// returns the index of the function with the given name, or -1 if not found
static int lookup_name(char *name, Fn **funcs, uint num_funcs);

// sets the value of call_graph[fn_a][fn_b]
static void set_edge(char *call_graph, uint num_funs, uint fn_a, uint fn_b,
                     char value);

// returns 1 if call_graph[fn_a][fn_b] == 1, else 0
static char get_edge(char *call_graph, uint num_funs, uint fn_a, uint fn_b);

// reverse toposorts the call graph and returns an array of function ids in that
// order callee comes before caller picks an arbitrary order when there are
// cycles
static uint *reverse_toposort(char *call_graph, uint num_funcs);

// helper to recurisively visit all callees of a function and add them to the
// order array
static void visit_callees(char *call_graph, uint num_funcs, uint fn_id,
                          char *visited, uint *order, uint *next);

// inlines the calls in the body of the given function
static void inline_fn(Fn **funcs, uint num_funcs, uint id, char *done,
                      CallStats *call_stats, InlineHeuristic heuristic);

static int should_inline_some(Fn *caller, Fn *callee, Ins *argument, Ins *call,
                              CallStats callee_stats);

// returns the id of the callee function if the target is a global address, else
// -1
static int callee_id(Fn *fn, Ref target, Fn **funcs, uint num_funcs);

/**
 * program: array of function pointers
 * opt: setting of what inline heuristic to use
 *
 * performs all necessary inlining, modifies `funcs` in place
 */
void inline_program(Fn **funcs, uint num_funcs, InlineOpt opt) {
  if (opt == InlineNone)
    return;

  // A null heuristic accepts every eligible call.
  InlineHeuristic heuristic = opt == InlineSome ? should_inline_some : NULL;

  // Promote frontend-created slots before checking callees for allocs.
  for (uint i = 0; i < num_funcs; i++) {
    Fn *fn = funcs[i];
    fillcfg(fn);
    filluse(fn);
    promote(fn);
  }

  CallStats *call_stats = calloc(num_funcs, sizeof(call_stats[0]));
  char *call_graph = make_call_graph(funcs, num_funcs, call_stats);
  uint *inlining_order = reverse_toposort(call_graph, num_funcs);
  char *done = calloc(num_funcs, sizeof(done[0]));
  for (uint i = 0; i < num_funcs; i++) {
    uint id = inlining_order[i];
    inline_fn(funcs, num_funcs, id, done, call_stats, heuristic);
    done[id] = 1;
  }
  free(done);
  free(inlining_order);
  free(call_graph);
  free(call_stats);
  return;
}

static char *make_call_graph(Fn **funcs, uint num_funcs, CallStats *call_stats) {
  char *call_graph = calloc(num_funcs * num_funcs, sizeof(call_graph[0]));
  for (uint i = 0; i < num_funcs; i++) {
    callgraph_from_fn(funcs, num_funcs, i, call_graph, call_stats);
  }
  return call_graph;
}

static void callgraph_from_fn(Fn **funcs, uint num_funcs, uint fn_id,
                              char *call_graph, CallStats *call_stats) {
  Fn *fn = funcs[fn_id];
  for (Blk *curr_blk = fn->start; curr_blk != NULL; curr_blk = curr_blk->link) {
    for (uint i = 0; i < curr_blk->nins; i++) {
      Ins curr_ins = curr_blk->ins[i];

      // non-call instructions don't matter for call graph
      if (curr_ins.op != Ocall)
        continue;

      call_stats[fn_id].outgoing_calls++;
      int other_fn_id = callee_id(fn, curr_ins.arg[0], funcs, num_funcs);
      if (other_fn_id >= 0) {
        call_stats[other_fn_id].incoming_sites++;
        set_edge(call_graph, num_funcs, fn_id, other_fn_id, 1);
      }
    }
  }
}

static int lookup_name(char *name, Fn **funcs, uint num_funcs) {
  for (uint i = 0; i < num_funcs; i++) {
    if (strcmp(name, funcs[i]->name) == 0) {
      return i;
    }
  }
  return -1;
}

static void set_edge(char *call_graph, uint num_funs, uint fn_a, uint fn_b,
                     char value) {
  call_graph[fn_a * num_funs + fn_b] = value;
}

static char get_edge(char *call_graph, uint num_funs, uint fn_a, uint fn_b) {
  return call_graph[fn_a * num_funs + fn_b] != 0;
}

static uint *reverse_toposort(char *call_graph, uint num_funcs) {
  uint *order = calloc(num_funcs, sizeof(order[0]));
  char *visited = calloc(num_funcs, sizeof(visited[0]));
  uint next = 0;
  for (uint fn_id = 0; fn_id < num_funcs; fn_id++) {
    visit_callees(call_graph, num_funcs, fn_id, visited, order, &next);
  }
  free(visited);
  return order;
}

static void visit_callees(char *call_graph, uint num_funcs, uint fn_id,
                          char *visited, uint *order, uint *next) {
  // early return out of visited nodes
  if (visited[fn_id])
    return;

  // dfs in post-order
  visited[fn_id] = 1;
  for (uint callee = 0; callee < num_funcs; callee++) {
    if (get_edge(call_graph, num_funcs, fn_id, callee))
      visit_callees(call_graph, num_funcs, callee, visited, order, next);
  }
  order[*next] = fn_id;
  *next += 1;
}

static int callee_id(Fn *caller, Ref target, Fn **funcs, uint num_funcs) {
  if (rtype(target) != RCon)
    return -1;

  Con *constant = &caller->con[target.val];
  if (constant->type != CAddr || constant->sym.type != SGlo || constant->bits.i)
    return -1;
  return lookup_name(str(constant->sym.id), funcs, num_funcs);
}

static Ins *first_arg(Fn *callee, Ins *argument, Ins *call) {
  Blk *entry = callee->start;
  if (argument < call && argument->op == Oarge &&
      (!entry->nins || entry->ins[0].op != Opare))
    return argument + 1;
  return argument;
}

static ulong procedure_size(Fn *fn) {
  ulong size = 0;
  for (Blk *block = fn->start; block; block = block->link) {
    size++; // The terminator.
    for (Phi *phi = block->phi; phi; phi = phi->link)
      size++;
    for (uint i = 0; i < block->nins; i++)
      if (block->ins[i].op != Onop && block->ins[i].op != Odbgloc)
        size++;
  }
  return size;
}

static int should_inline_some(Fn *caller, Fn *callee, Ins *argument, Ins *call,
                              CallStats callee_stats) {
  if (callee_stats.outgoing_calls && callee_stats.incoming_sites != 1) {
    uint constant_arguments = 0;
    for (Ins *arg = first_arg(callee, argument, call); arg < call; arg++)
      if (rtype(arg->arg[0]) == RCon)
        constant_arguments++;
    if (constant_arguments <= INLINE_CONSTANT_ARGUMENT_THRESHOLD)
      return 0;
  }

  ulong callee_size = procedure_size(callee);
  if (callee_size < INLINE_SMALL_CALLEE_SIZE)
    return 1;

  // Remove the call and arguments, then add the jump into the cloned body.
  ulong result_size = procedure_size(caller) + callee_size - (call - argument);
  if (!req(call->to, R)) {
    result_size++; // Copy into the original destination in the continuation.
    for (Blk *block = callee->start; block; block = block->link)
      if (isret(block->jmp.type))
        result_size++;
  }
  return result_size < INLINE_RESULT_SIZE_LIMIT;
}

static int can_inline(Fn *callee, Ins *argument, Ins *call) {
  // This pass handles scalar calls without callee stack allocations.
  if (callee->vararg || callee->retty >= 0 || rtype(call->arg[1]) == RType)
    return 0;

  Blk *entry = callee->start;
  argument = first_arg(callee, argument, call);
  Ins *end = entry->ins + entry->nins;
  for (Ins *parameter = entry->ins; parameter < end && ispar(parameter->op);
       parameter++, argument++) {
    if (parameter->op == Oparc || argument == call ||
        argument->op != Oarg + (parameter->op - Opar) ||
        argument->cls != parameter->cls)
      return 0;
  }
  if (argument != call)
    return 0;

  for (Blk *block = entry; block; block = block->link) {
    for (uint i = 0; i < block->nins; i++)
      if (isalloc(block->ins[i].op))
        return 0;

    int return_kind = block->jmp.type;
    if (!isret(return_kind))
      continue;
    if (req(call->to, R) != (return_kind == Jret0))
      return 0;
    int return_class = isretbh(return_kind) ? Kw : return_kind - Jretw;
    if (return_kind != Jret0 && return_kind != Jretc &&
        call->cls != return_class)
      return 0;
  }
  return 1;
}

static Blk *inline_blk(Fn *caller) {
  Blk *block = newblk();
  block->id = caller->nblk++;
  block->name = strf(PFn, "inl.%u", block->id);
  return block;
}

static Ref inline_ref(Ref ref, int temp_offset, Ref *constants) {
  if (rtype(ref) == RTmp)
    return TMP(ref.val + temp_offset);
  if (rtype(ref) == RCon)
    return constants[ref.val];
  return ref;
}

static void replace_phi_pred(Blk *successor, Blk *predecessor,
                             Blk *replacement) {
  if (!successor)
    return;
  for (Phi *phi = successor->phi; phi; phi = phi->link)
    for (uint i = 0; i < phi->narg; i++)
      if (phi->blk[i] == predecessor)
        phi->blk[i] = replacement;
}

static Blk *split_at_call(Fn *caller, Blk *call_block, Ins *first_argument,
                          Ins *call, Ref result) {
  Blk *continuation = inline_blk(caller);
  continuation->jmp = call_block->jmp;
  continuation->s1 = call_block->s1;
  continuation->s2 = call_block->s2;
  continuation->link = call_block->link;
  replace_phi_pred(continuation->s1, call_block, continuation);
  replace_phi_pred(continuation->s2, call_block, continuation);

  uint tail_count = call_block->ins + call_block->nins - call - 1;
  vgrow(&continuation->ins, tail_count + 1);
  Ins *next_instruction = continuation->ins;
  // Give the original call destination a single definition for existing phis.
  if (!req(result, R))
    *next_instruction++ = (Ins){Ocopy, call->cls, call->to, {result}};
  Ins *end = icpy(next_instruction, call + 1, tail_count);
  continuation->nins = end - continuation->ins;
  call_block->nins = first_argument - call_block->ins;
  return continuation;
}

static void clone_phis(Blk *clone, Blk *original, Blk **block_map,
                       int temp_offset, Ref *constants) {
  Phi **next_phi = &clone->phi;
  for (Phi *phi = original->phi; phi; phi = phi->link) {
    Phi *copy = alloc(sizeof *copy);
    *copy = *phi;
    copy->link = 0;
    copy->to = inline_ref(phi->to, temp_offset, constants);
    copy->arg = vnew(phi->narg, sizeof copy->arg[0], PFn);
    copy->blk = vnew(phi->narg, sizeof copy->blk[0], PFn);
    for (uint i = 0; i < phi->narg; i++) {
      copy->arg[i] = inline_ref(phi->arg[i], temp_offset, constants);
      copy->blk[i] = block_map[phi->blk[i]->id];
    }
    *next_phi = copy;
    next_phi = &copy->link;
  }
}

static void clone_ins(Blk *clone, Blk *original, Ins *argument, int temp_offset,
                      Ref *constants) {
  vgrow(&clone->ins, original->nins + 1);
  for (uint i = 0; i < original->nins; i++) {
    Ins copy = original->ins[i];
    copy.to = inline_ref(copy.to, temp_offset, constants);
    copy.arg[0] = inline_ref(copy.arg[0], temp_offset, constants);
    copy.arg[1] = inline_ref(copy.arg[1], temp_offset, constants);
    if (ispar(copy.op)) {
      // Apple arm64 also extends sub-word call arguments.
      int bind_op = isparbh(copy.op) && T.abi0 != elimsb
                        ? Oextsb + (copy.op - Oparsb)
                        : Ocopy;
      copy = (Ins){bind_op, copy.cls, copy.to, {argument++->arg[0]}};
    }
    clone->ins[i] = copy;
  }
  clone->nins = original->nins;
}

static void jump_to(Blk *block, Blk *target) {
  block->jmp.type = Jjmp;
  block->jmp.arg = R;
  block->s1 = target;
  block->s2 = 0;
}

static void inline_return(Blk *block, Blk *continuation, Ref result,
                          int result_class) {
  if (!req(result, R)) {
    int return_kind = block->jmp.type;
    int copy_op = isretbh(return_kind) && T.abi0 != elimsb
                      ? Oextsb + (return_kind - Jretsb)
                      : Ocopy;
    block->ins[block->nins++] =
        (Ins){copy_op, result_class, result, {block->jmp.arg}};
  }
  jump_to(block, continuation);
}

static Blk *inline_call(Fn *caller, Blk *call_block, Ins *first_argument,
                        Ins *call, Fn *callee) {
  Ref *constants = emalloc(callee->ncon * sizeof constants[0]);
  constants[0] = UNDEF;
  for (int i = 1; i < callee->ncon; i++)
    constants[i] = newcon(&callee->con[i], caller);

  int temp_offset = caller->ntmp - Tmp0;
  for (int i = Tmp0; i < callee->ntmp; i++)
    newtmp("inl", callee->tmp[i].cls, caller);

  // SSA joins the paths that write this private result.
  Ref result = req(call->to, R) ? R : newtmp("inl", call->cls, caller);
  Blk *continuation =
      split_at_call(caller, call_block, first_argument, call, result);
  Blk **block_map = emalloc(callee->nblk * sizeof block_map[0]);
  Blk **next_block = &call_block->link;
  for (Blk *original = callee->start; original; original = original->link) {
    Blk *clone = inline_blk(caller);
    block_map[original->id] = clone;
    *next_block = clone;
    next_block = &clone->link;
  }
  *next_block = continuation;

  Ins *arguments = first_arg(callee, first_argument, call);
  for (Blk *original = callee->start; original; original = original->link) {
    Blk *clone = block_map[original->id];
    clone_phis(clone, original, block_map, temp_offset, constants);
    clone_ins(clone, original, arguments, temp_offset, constants);
    clone->jmp = original->jmp;
    clone->jmp.arg = inline_ref(original->jmp.arg, temp_offset, constants);
    clone->s1 = original->s1 ? block_map[original->s1->id] : 0;
    clone->s2 = original->s2 ? block_map[original->s2->id] : 0;
    if (isret(clone->jmp.type))
      inline_return(clone, continuation, result, call->cls);
  }
  jump_to(call_block, call_block->link);
  free(constants);
  free(block_map);
  return continuation;
}

static void inline_fn(Fn **funcs, uint num_funcs, uint caller_id, char *done,
                      CallStats *call_stats, InlineHeuristic heuristic) {
  Fn *caller = funcs[caller_id];
  Blk *block = caller->start;
  uint next_instruction = block->nins;
  // Keep the caller's entry allocations in the entry block.
  while (next_instruction && !isalloc(block->ins[next_instruction - 1].op))
    next_instruction--;

  for (; block; block = block->link, next_instruction = 0) {
    while (next_instruction < block->nins) {
      Ins *call = &block->ins[next_instruction++];
      if (call->op != Ocall)
        continue;

      int callee_index = callee_id(caller, call->arg[0], funcs, num_funcs);
      // Only expand completed callees. DFS back edges stay calls.
      if (callee_index < 0 || !done[callee_index])
        continue;

      Ins *first_argument = call;
      while (first_argument > block->ins && isarg((first_argument - 1)->op))
        first_argument--;
      Fn *callee = funcs[callee_index];
      CallStats callee_stats = call_stats[callee_index];
      if (!can_inline(callee, first_argument, call))
        continue;
      if (heuristic &&
          !heuristic(caller, callee, first_argument, call, callee_stats))
        continue;

      block = inline_call(caller, block, first_argument, call, callee);
      call_stats[caller_id].outgoing_calls--;
      call_stats[caller_id].outgoing_calls += callee_stats.outgoing_calls;
      next_instruction = 0;
    }
  }
}
