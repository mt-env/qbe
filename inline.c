#include "all.h"

// returns an n x n matrix of chars, where call_graph[i][j] == 1 if function i
// calls function j
static char *make_call_graph(Fn **funcs, uint num_funcs);

// fills in the call graph for a single function
static void callgraph_from_fn(Fn **funcs, uint num_funcs, uint fn_id,
                              char *call_graph);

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

/**
 * program: array of function pointers
 * opt: setting of what inline heuristic to use
 *
 * performs all necessary inlining, modifies `funcs` in place
 */
void inline_program(Fn **funcs, uint num_funcs, InlineOpt opt) {
  if (opt == InlineNone) {
    return;
  }

  char *call_graph = make_call_graph(funcs, num_funcs);
  uint *inlining_order = reverse_toposort(call_graph, num_funcs);
  // TODO perform inlining in this order
  free(inlining_order);
  free(call_graph);
  return;
}

static inline char *make_call_graph(Fn **funcs, uint num_funcs) {
  char *call_graph = calloc(num_funcs * num_funcs, sizeof(call_graph[0]));
  for (uint i = 0; i < num_funcs; i++) {
    callgraph_from_fn(funcs, num_funcs, i, call_graph);
  }
  return call_graph;
}

static void callgraph_from_fn(Fn **funcs, uint num_funcs, uint fn_id,
                              char *call_graph) {
  Fn *fn = funcs[fn_id];
  for (Blk *curr_blk = fn->start; curr_blk != NULL; curr_blk = curr_blk->link) {
    for (uint i = 0; i < curr_blk->nins; i++) {
      Ins curr_ins = curr_blk->ins[i];

      // non-call instructions don't matter for call graph
      if (curr_ins.op != Ocall)
        continue;

      // if the target isn't a constant, it's an indirect call
      // i'm not doing anything with that
      Ref target = curr_ins.arg[0];
      if (rtype(target) != RCon)
        continue;

      // the constant has to be a C address
      Con *con = &fn->con[target.val];
      if (con->type != CAddr)
        continue;

      // grab the string name, look up the id, and set the call graph entry
      //
      // if the id doesn't exist, it's an external function that we don't track
      // in the call graph
      char *callee_name = str(con->sym.id);
      int other_fn_id = lookup_name(callee_name, funcs, num_funcs);
      if (other_fn_id == -1)
        continue;

      set_edge(call_graph, num_funcs, fn_id, other_fn_id, 1);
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
