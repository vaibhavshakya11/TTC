#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

using Clock = std::chrono::steady_clock;

struct Market {
  std::string name;
  std::vector<std::vector<int>> pref;

  std::size_t relevant_entries() const {
    std::size_t result = 0;
    for (const auto& list : pref) result += list.size();
    return result;
  }

  int max_d() const {
    std::size_t result = 0;
    for (const auto& list : pref) result = std::max(result, list.size());
    return static_cast<int>(result);
  }
};

struct Metrics {
  std::size_t n = 0;
  std::size_t m = 0;
  std::size_t rounds = 0;
  std::size_t cycles = 0;
  std::size_t vertex_scans = 0;
  std::size_t pointer_skips = 0;
  std::size_t max_cycle_length = 0;
  std::size_t max_removed_round = 0;
  std::size_t max_pointer_skips_round = 0;
  double milliseconds = 0.0;
};

struct RunResult {
  std::vector<int> outcome;
  std::vector<int> exit_round;
  Metrics metrics;
};

struct FrontierMetrics {
  std::size_t rounds = 0;
  std::size_t quotient_vertices = 0;
  std::size_t quotient_cycles = 0;
  std::size_t root_queries = 0;
  std::size_t path_queries = 0;
  std::size_t path_vertices = 0;
  std::size_t preference_skips = 0;
  std::size_t links = 0;
  std::size_t cuts = 0;
  std::size_t max_frontier = 0;
  std::size_t root_parent_steps = 0;
  int worker_threads = 1;
  double milliseconds = 0.0;
};

struct FrontierResult {
  std::vector<int> outcome;
  FrontierMetrics metrics;
};

template <class Function>
static void parallel_ranges(std::size_t count, int requested_threads,
                            std::size_t minimum_items_per_thread, Function function) {
  if (count == 0) return;
  const int useful_threads = static_cast<int>(
      std::min<std::size_t>(std::max(1, requested_threads),
                            (count + minimum_items_per_thread - 1) /
                                minimum_items_per_thread));
  if (useful_threads <= 1) {
    function(0, count, 0);
    return;
  }
  std::vector<std::thread> workers;
  workers.reserve(static_cast<std::size_t>(useful_threads - 1));
  for (int worker = 1; worker < useful_threads; ++worker) {
    const std::size_t begin = count * static_cast<std::size_t>(worker) /
                              static_cast<std::size_t>(useful_threads);
    const std::size_t end = count * static_cast<std::size_t>(worker + 1) /
                            static_cast<std::size_t>(useful_threads);
    workers.emplace_back([&, begin, end, worker] { function(begin, end, worker); });
  }
  function(0, count / static_cast<std::size_t>(useful_threads), 0);
  for (auto& worker : workers) worker.join();
}

// A rooted link-cut tree. Unlike the usual evert interface, represented-tree
// roots are kept fixed: edges are always linked from a directed root to its new
// parent, and cut_parent(x) removes x's unique outgoing forest edge. This makes
// find_root(x) exactly the directed component-root query needed by TTC.
class RootedLinkCutTree {
 public:
  explicit RootedLinkCutTree(int n) : nodes_(n) {}

  int find_root(int x) {
    access(x);
    int root = x;
    while (nodes_[root].child[0] != -1) root = nodes_[root].child[0];
    splay(root);
    return root;
  }

  void link_root(int root, int parent) {
    access(root);
    if (nodes_[root].child[0] != -1) {
      throw std::runtime_error("link_root called on a non-root");
    }
    if (find_root(parent) == root) {
      throw std::runtime_error("link_root would create a cycle");
    }
    nodes_[root].parent = parent;
  }

  void cut_parent(int x) {
    access(x);
    const int ancestors = nodes_[x].child[0];
    if (ancestors == -1) throw std::runtime_error("cut_parent called on a root");
    nodes_[x].child[0] = -1;
    nodes_[ancestors].parent = -1;
  }

  // After access(x), x's auxiliary splay contains exactly the represented path
  // from the directed tree root to x. Order is immaterial to the TTC caller.
  void append_path_to_root(int x, std::vector<int>& output) {
    access(x);
    std::vector<int> pending;
    pending.push_back(x);
    while (!pending.empty()) {
      const int v = pending.back();
      pending.pop_back();
      output.push_back(v);
      if (nodes_[v].child[0] != -1) pending.push_back(nodes_[v].child[0]);
      if (nodes_[v].child[1] != -1) pending.push_back(nodes_[v].child[1]);
    }
  }

 private:
  struct Node {
    int child[2] = {-1, -1};
    int parent = -1;
  };

  std::vector<Node> nodes_;

  bool is_aux_root(int x) const {
    const int p = nodes_[x].parent;
    return p == -1 || (nodes_[p].child[0] != x && nodes_[p].child[1] != x);
  }

  void rotate(int x) {
    const int p = nodes_[x].parent;
    const int g = nodes_[p].parent;
    const int direction = (nodes_[p].child[1] == x);
    const int middle = nodes_[x].child[direction ^ 1];
    if (!is_aux_root(p)) nodes_[g].child[nodes_[g].child[1] == p] = x;
    nodes_[x].parent = g;
    nodes_[x].child[direction ^ 1] = p;
    nodes_[p].parent = x;
    nodes_[p].child[direction] = middle;
    if (middle != -1) nodes_[middle].parent = p;
  }

  void splay(int x) {
    while (!is_aux_root(x)) {
      const int p = nodes_[x].parent;
      const int g = nodes_[p].parent;
      if (!is_aux_root(p)) {
        const bool zigzig = (nodes_[p].child[0] == x) == (nodes_[g].child[0] == p);
        rotate(zigzig ? p : x);
      }
      rotate(x);
    }
  }

  void access(int x) {
    int last = -1;
    for (int y = x; y != -1; y = nodes_[y].parent) {
      splay(y);
      nodes_[y].child[1] = last;
      if (last != -1) nodes_[last].parent = y;
      last = y;
    }
    splay(x);
  }
};

static void validate_market(const Market& market) {
  const int n = static_cast<int>(market.pref.size());
  if (n == 0) throw std::runtime_error("market must be nonempty");
  for (int i = 0; i < n; ++i) {
    const auto& list = market.pref[i];
    if (list.empty() || list.back() != i) {
      throw std::runtime_error("every relevant list must end in the owner's house");
    }
    std::vector<char> seen(n, false);
    for (int h : list) {
      if (h < 0 || h >= n || seen[h]) {
        throw std::runtime_error("preference lists must contain distinct valid houses");
      }
      seen[h] = true;
    }
  }
}

static void validate_outcome(const Market& market, const std::vector<int>& outcome) {
  const int n = static_cast<int>(market.pref.size());
  if (static_cast<int>(outcome.size()) != n) throw std::runtime_error("bad outcome size");
  std::vector<int> owner_count(n, 0);
  for (int i = 0; i < n; ++i) {
    if (outcome[i] < 0 || outcome[i] >= n) throw std::runtime_error("unassigned agent");
    ++owner_count[outcome[i]];
    if (std::find(market.pref[i].begin(), market.pref[i].end(), outcome[i]) ==
        market.pref[i].end()) {
      throw std::runtime_error("outcome violates individual rationality");
    }
  }
  for (int count : owner_count) {
    if (count != 1) throw std::runtime_error("outcome is not a permutation of houses");
  }
}

// Exact simultaneous-round TTC. Its deliberately exposed cost is
// sum_t |S_t|: every live functional graph is rediscovered from scratch.
static RunResult run_round_rebuild(const Market& market) {
  validate_market(market);
  const int n = static_cast<int>(market.pref.size());
  RunResult result;
  result.outcome.assign(n, -1);
  result.exit_round.assign(n, -1);
  result.metrics.n = n;
  result.metrics.m = market.relevant_entries();

  std::vector<char> alive(n, true);
  std::vector<std::size_t> head(n, 0);
  std::vector<int> successor(n, -1);
  std::vector<char> processed(n, false), in_cycle(n, false);
  std::vector<int> token_seen(n, 0), position(n, -1), path;
  int traversal_token = 0;
  int remaining = n;

  const auto begin = Clock::now();
  while (remaining > 0) {
    ++result.metrics.rounds;
    std::size_t live_count = 0;
    std::size_t pointer_skips_this_round = 0;
    for (int i = 0; i < n; ++i) {
      if (!alive[i]) continue;
      ++live_count;
      const auto& list = market.pref[i];
      while (!alive[list[head[i]]]) {
        ++head[i];
        ++result.metrics.pointer_skips;
        ++pointer_skips_this_round;
      }
      successor[i] = list[head[i]];
    }
    result.metrics.vertex_scans += live_count;
    result.metrics.max_pointer_skips_round =
        std::max(result.metrics.max_pointer_skips_round, pointer_skips_this_round);

    std::fill(processed.begin(), processed.end(), false);
    std::fill(in_cycle.begin(), in_cycle.end(), false);
    std::size_t removed_this_round = 0;

    for (int start = 0; start < n; ++start) {
      if (!alive[start] || processed[start]) continue;
      ++traversal_token;
      path.clear();
      int v = start;
      while (!processed[v] && token_seen[v] != traversal_token) {
        token_seen[v] = traversal_token;
        position[v] = static_cast<int>(path.size());
        path.push_back(v);
        v = successor[v];
      }
      if (token_seen[v] == traversal_token) {
        const int cycle_begin = position[v];
        const std::size_t cycle_length = path.size() - static_cast<std::size_t>(cycle_begin);
        ++result.metrics.cycles;
        result.metrics.max_cycle_length =
            std::max(result.metrics.max_cycle_length, cycle_length);
        for (std::size_t j = static_cast<std::size_t>(cycle_begin); j < path.size(); ++j) {
          in_cycle[path[j]] = true;
        }
      }
      for (int x : path) processed[x] = true;
    }

    for (int i = 0; i < n; ++i) {
      if (!in_cycle[i]) continue;
      result.outcome[i] = successor[i];
      result.exit_round[i] = static_cast<int>(result.metrics.rounds);
      alive[i] = false;
      --remaining;
      ++removed_this_round;
    }
    if (removed_this_round == 0) throw std::runtime_error("functional graph had no cycle");
    result.metrics.max_removed_round =
        std::max(result.metrics.max_removed_round, removed_this_round);
  }
  const auto end = Clock::now();
  result.metrics.milliseconds =
      std::chrono::duration<double, std::milli>(end - begin).count();
  validate_outcome(market, result.outcome);
  return result;
}

// Removes one currently available cycle at a time. Strict TTC has the same final
// outcome for every cycle-removal order. Used only as an independent test oracle.
static std::vector<int> run_one_cycle_oracle(const Market& market) {
  const int n = static_cast<int>(market.pref.size());
  std::vector<char> alive(n, true);
  std::vector<std::size_t> head(n, 0);
  std::vector<int> outcome(n, -1), seen(n, 0), position(n, -1), path;
  int token = 0, remaining = n;
  while (remaining > 0) {
    const int start = static_cast<int>(std::find(alive.begin(), alive.end(), true) - alive.begin());
    ++token;
    path.clear();
    int v = start;
    while (seen[v] != token) {
      seen[v] = token;
      position[v] = static_cast<int>(path.size());
      path.push_back(v);
      const auto& list = market.pref[v];
      while (!alive[list[head[v]]]) ++head[v];
      v = list[head[v]];
    }
    const int cycle_begin = position[v];
    for (std::size_t j = static_cast<std::size_t>(cycle_begin); j < path.size(); ++j) {
      const int x = path[j];
      const auto& list = market.pref[x];
      while (!alive[list[head[x]]]) ++head[x];
      outcome[x] = list[head[x]];
    }
    for (std::size_t j = static_cast<std::size_t>(cycle_begin); j < path.size(); ++j) {
      alive[path[j]] = false;
      --remaining;
    }
  }
  validate_outcome(market, outcome);
  return outcome;
}

// Linear-work sequential TTC in the style of Abraham--Cechlarova--Manlove--
// Mehlhorn. A live path is kept on a stack. When its suffix closes a cycle, the
// suffix is allocated and deleted; the surviving prefix then continues after
// advancing past the newly unavailable houses. Every vertex is pushed once and
// every relevant list entry is skipped at most once, for O(n + m) total work.
static std::pair<std::vector<int>, double> run_linear_stack(const Market& market) {
  validate_market(market);
  const int n = static_cast<int>(market.pref.size());
  std::vector<char> alive(n, true);
  std::vector<std::size_t> head(n, 0);
  std::vector<int> outcome(n, -1), position(n, -1), stack;
  stack.reserve(n);

  const auto begin = Clock::now();
  for (int start = 0; start < n; ++start) {
    if (!alive[start]) continue;
    stack.clear();
    stack.push_back(start);
    position[start] = 0;

    while (!stack.empty()) {
      const int v = stack.back();
      const auto& list = market.pref[v];
      while (!alive[list[head[v]]]) ++head[v];
      const int w = list[head[v]];

      if (position[w] < 0) {
        position[w] = static_cast<int>(stack.size());
        stack.push_back(w);
        continue;
      }

      const std::size_t cycle_begin = static_cast<std::size_t>(position[w]);
      for (std::size_t j = cycle_begin; j < stack.size(); ++j) {
        const int x = stack[j];
        const auto& x_list = market.pref[x];
        while (!alive[x_list[head[x]]]) ++head[x];
        outcome[x] = x_list[head[x]];
      }
      for (std::size_t j = cycle_begin; j < stack.size(); ++j) {
        const int x = stack[j];
        alive[x] = false;
        position[x] = -1;
      }
      stack.resize(cycle_begin);
    }
  }
  const auto end = Clock::now();
  validate_outcome(market, outcome);
  return {outcome, std::chrono::duration<double, std::milli>(end - begin).count()};
}

// Change-driven TTC using the root-quotient invariant.
//
// At the beginning of a round, the maintained top-choice edges form a directed
// forest. Its roots are exactly the frontier agents whose former choices were
// deleted. After each root selects a new live house, contract every forest tree
// to its root. This gives a functional quotient graph on the frontier. Quotient
// cycles expand to precisely the new TTC cycles through root-to-target paths.
// All other new root edges can be linked into the forest. Deleting the expanded
// cycles exposes the frontier for the next round.
static FrontierResult run_frontier_lct(const Market& market) {
  validate_market(market);
  const int n = static_cast<int>(market.pref.size());
  FrontierResult result;
  result.outcome.assign(n, -1);

  RootedLinkCutTree forest(n);
  std::vector<char> alive(n, true);
  std::vector<std::size_t> head(n, 0);
  std::vector<int> successor(n, -1);

  // Intrusive child lists represent the current directed forest explicitly.
  std::vector<int> forest_parent(n, -1), first_child(n, -1);
  std::vector<int> previous_sibling(n, -1), next_sibling(n, -1);
  std::size_t forest_edges = 0;

  auto add_forest_edge = [&](int child, int parent) {
    if (forest_parent[child] != -1) throw std::runtime_error("forest child already linked");
    forest.link_root(child, parent);
    forest_parent[child] = parent;
    previous_sibling[child] = -1;
    next_sibling[child] = first_child[parent];
    if (first_child[parent] != -1) previous_sibling[first_child[parent]] = child;
    first_child[parent] = child;
    ++forest_edges;
    ++result.metrics.links;
  };

  auto remove_forest_edge = [&](int child) {
    const int parent = forest_parent[child];
    if (parent == -1) throw std::runtime_error("forest child has no parent");
    forest.cut_parent(child);
    const int previous = previous_sibling[child];
    const int next = next_sibling[child];
    if (previous == -1) first_child[parent] = next;
    else next_sibling[previous] = next;
    if (next != -1) previous_sibling[next] = previous;
    forest_parent[child] = -1;
    previous_sibling[child] = -1;
    next_sibling[child] = -1;
    --forest_edges;
    ++result.metrics.cuts;
  };

  std::vector<int> frontier(n);
  std::iota(frontier.begin(), frontier.end(), 0);
  std::vector<int> frontier_index(n, -1), quotient_next;
  std::vector<int> visit_token, visit_position, path;
  std::vector<char> quotient_cycle;
  std::vector<int> cycle_mark(n, 0), expanded_path, cycle_vertices;
  int token = 0;
  int cycle_token = 0;
  int remaining = n;

  const auto begin = Clock::now();
  while (remaining > 0) {
    if (frontier.empty()) throw std::runtime_error("nonempty market has empty frontier");
    ++result.metrics.rounds;
    result.metrics.quotient_vertices += frontier.size();
    result.metrics.max_frontier = std::max(result.metrics.max_frontier, frontier.size());

    const int k = static_cast<int>(frontier.size());
    quotient_next.assign(k, -1);
    quotient_cycle.assign(k, false);
    visit_token.assign(k, 0);
    visit_position.assign(k, -1);
    for (int j = 0; j < k; ++j) frontier_index[frontier[j]] = j;

    for (int j = 0; j < k; ++j) {
      const int root = frontier[j];
      if (!alive[root] || forest_parent[root] != -1) {
        throw std::runtime_error("frontier invariant violated");
      }
      const auto& list = market.pref[root];
      while (!alive[list[head[root]]]) {
        ++head[root];
        ++result.metrics.preference_skips;
      }
      successor[root] = list[head[root]];
      const int target_root =
          forest_edges == 0 ? successor[root] : forest.find_root(successor[root]);
      ++result.metrics.root_queries;
      const int target_index = frontier_index[target_root];
      if (target_index < 0) throw std::runtime_error("forest root missing from frontier");
      quotient_next[j] = target_index;
    }

    // Find all cycles of the functional quotient graph.
    for (int start = 0; start < k; ++start) {
      if (visit_token[start] != 0) continue;
      ++token;
      path.clear();
      int v = start;
      while (visit_token[v] == 0) {
        visit_token[v] = token;
        visit_position[v] = static_cast<int>(path.size());
        path.push_back(v);
        v = quotient_next[v];
      }
      if (visit_token[v] == token) {
        ++result.metrics.quotient_cycles;
        for (std::size_t j = static_cast<std::size_t>(visit_position[v]); j < path.size();
             ++j) {
          quotient_cycle[path[j]] = true;
        }
      }
      for (int x : path) visit_token[x] = -1;
    }

    // Expand each quotient-cycle edge root->target into the unique forest path
    // target->target_root. These paths are vertex-disjoint.
    ++cycle_token;
    cycle_vertices.clear();
    for (int j = 0; j < k; ++j) {
      if (!quotient_cycle[j]) continue;
      const int root = frontier[j];
      expanded_path.clear();
      if (forest_edges == 0) expanded_path.push_back(successor[root]);
      else forest.append_path_to_root(successor[root], expanded_path);
      ++result.metrics.path_queries;
      result.metrics.path_vertices += expanded_path.size();
      for (int x : expanded_path) {
        if (cycle_mark[x] == cycle_token) continue;
        cycle_mark[x] = cycle_token;
        cycle_vertices.push_back(x);
      }
    }
    if (cycle_vertices.empty()) throw std::runtime_error("quotient graph had no cycle");

    // New edges outside quotient cycles cannot create an undirected cycle after
    // one edge per quotient cycle is omitted, so they may all enter the forest.
    for (int j = 0; j < k; ++j) {
      if (!quotient_cycle[j]) add_forest_edge(frontier[j], successor[frontier[j]]);
    }

    for (int x : cycle_vertices) {
      if (!alive[x]) throw std::runtime_error("cycle expansion repeated a deleted vertex");
      if (successor[x] == -1) successor[x] = forest_parent[x];
      if (successor[x] == -1) throw std::runtime_error("cycle vertex has no successor");
      result.outcome[x] = successor[x];
    }
    for (int x : cycle_vertices) {
      alive[x] = false;
      --remaining;
    }

    std::vector<int> next_frontier;
    for (int x : cycle_vertices) {
      if (forest_parent[x] != -1) remove_forest_edge(x);
      while (first_child[x] != -1) {
        const int child = first_child[x];
        remove_forest_edge(child);
        if (alive[child]) next_frontier.push_back(child);
      }
    }

    for (int root : frontier) frontier_index[root] = -1;
    frontier.swap(next_frontier);
  }
  const auto end = Clock::now();
  result.metrics.milliseconds =
      std::chrono::duration<double, std::milli>(end - begin).count();
  validate_outcome(market, result.outcome);
  return result;
}

// Engineering backend for the same root-quotient algorithm. The represented
// forest is stored as explicit parent/child pointers. Root and expansion-path
// queries in a batch are independent and run on several CPU workers; structural
// changes are then committed sequentially. This backend is useful for measured
// multicore scaling, but unlike the RC-tree algorithm in the proof it can take
// linear work per root query on a tall forest.
static FrontierResult run_frontier_parent_parallel(const Market& market,
                                                   int requested_threads) {
  validate_market(market);
  const int n = static_cast<int>(market.pref.size());
  FrontierResult result;
  result.outcome.assign(n, -1);
  result.metrics.worker_threads = std::max(1, requested_threads);

  std::vector<char> alive(n, true);
  std::vector<std::size_t> head(n, 0);
  std::vector<int> successor(n, -1);
  std::vector<int> forest_parent(n, -1), first_child(n, -1);
  std::vector<int> previous_sibling(n, -1), next_sibling(n, -1);

  auto add_forest_edge = [&](int child, int parent) {
    if (forest_parent[child] != -1) throw std::runtime_error("forest child already linked");
    forest_parent[child] = parent;
    previous_sibling[child] = -1;
    next_sibling[child] = first_child[parent];
    if (first_child[parent] != -1) previous_sibling[first_child[parent]] = child;
    first_child[parent] = child;
    ++result.metrics.links;
  };

  auto remove_forest_edge = [&](int child) {
    const int parent = forest_parent[child];
    if (parent == -1) throw std::runtime_error("forest child has no parent");
    const int previous = previous_sibling[child];
    const int next = next_sibling[child];
    if (previous == -1) first_child[parent] = next;
    else next_sibling[previous] = next;
    if (next != -1) previous_sibling[next] = previous;
    forest_parent[child] = -1;
    previous_sibling[child] = -1;
    next_sibling[child] = -1;
    ++result.metrics.cuts;
  };

  std::vector<int> frontier(n);
  std::iota(frontier.begin(), frontier.end(), 0);
  std::vector<int> frontier_index(n, -1), quotient_next;
  std::vector<int> visit_token, visit_position, path;
  std::vector<char> quotient_cycle;
  int token = 0;
  int remaining = n;

  const auto begin = Clock::now();
  while (remaining > 0) {
    if (frontier.empty()) throw std::runtime_error("nonempty market has empty frontier");
    ++result.metrics.rounds;
    result.metrics.quotient_vertices += frontier.size();
    result.metrics.max_frontier = std::max(result.metrics.max_frontier, frontier.size());

    const int k = static_cast<int>(frontier.size());
    quotient_next.assign(k, -1);
    quotient_cycle.assign(k, false);
    visit_token.assign(k, 0);
    visit_position.assign(k, -1);
    for (int j = 0; j < k; ++j) frontier_index[frontier[j]] = j;

    std::vector<std::size_t> local_skips(static_cast<std::size_t>(result.metrics.worker_threads),
                                         0);
    std::vector<std::size_t> local_steps(static_cast<std::size_t>(result.metrics.worker_threads),
                                         0);
    parallel_ranges(frontier.size(), result.metrics.worker_threads, 4096,
                    [&](std::size_t range_begin, std::size_t range_end, int worker) {
      std::size_t skips = 0;
      std::size_t steps = 0;
      for (std::size_t index = range_begin; index < range_end; ++index) {
        const int root = frontier[index];
        if (!alive[root] || forest_parent[root] != -1) {
          throw std::runtime_error("frontier invariant violated");
        }
        const auto& list = market.pref[root];
        while (!alive[list[head[root]]]) {
          ++head[root];
          ++skips;
        }
        successor[root] = list[head[root]];
        int target_root = successor[root];
        while (forest_parent[target_root] != -1) {
          target_root = forest_parent[target_root];
          ++steps;
        }
        const int target_index = frontier_index[target_root];
        if (target_index < 0) throw std::runtime_error("forest root missing from frontier");
        quotient_next[index] = target_index;
      }
      local_skips[static_cast<std::size_t>(worker)] += skips;
      local_steps[static_cast<std::size_t>(worker)] += steps;
    });
    result.metrics.preference_skips +=
        std::accumulate(local_skips.begin(), local_skips.end(), std::size_t{0});
    result.metrics.root_parent_steps +=
        std::accumulate(local_steps.begin(), local_steps.end(), std::size_t{0});
    result.metrics.root_queries += frontier.size();

    for (int start = 0; start < k; ++start) {
      if (visit_token[start] != 0) continue;
      ++token;
      path.clear();
      int v = start;
      while (visit_token[v] == 0) {
        visit_token[v] = token;
        visit_position[v] = static_cast<int>(path.size());
        path.push_back(v);
        v = quotient_next[v];
      }
      if (visit_token[v] == token) {
        ++result.metrics.quotient_cycles;
        for (std::size_t j = static_cast<std::size_t>(visit_position[v]); j < path.size();
             ++j) {
          quotient_cycle[path[j]] = true;
        }
      }
      for (int x : path) visit_token[x] = -1;
    }

    std::vector<int> cycle_roots;
    cycle_roots.reserve(static_cast<std::size_t>(k));
    for (int j = 0; j < k; ++j) {
      if (quotient_cycle[j]) cycle_roots.push_back(j);
    }
    std::vector<std::vector<int>> expanded(cycle_roots.size());
    parallel_ranges(cycle_roots.size(), result.metrics.worker_threads, 2048,
                    [&](std::size_t range_begin, std::size_t range_end, int) {
      for (std::size_t index = range_begin; index < range_end; ++index) {
        const int quotient_index = cycle_roots[index];
        const int root = frontier[quotient_index];
        int x = successor[root];
        while (x != -1) {
          expanded[index].push_back(x);
          x = forest_parent[x];
        }
      }
    });
    std::vector<int> cycle_vertices;
    for (auto& expanded_path : expanded) {
      ++result.metrics.path_queries;
      result.metrics.path_vertices += expanded_path.size();
      cycle_vertices.insert(cycle_vertices.end(), expanded_path.begin(), expanded_path.end());
    }
    if (cycle_vertices.empty()) throw std::runtime_error("quotient graph had no cycle");

    for (int j = 0; j < k; ++j) {
      if (!quotient_cycle[j]) add_forest_edge(frontier[j], successor[frontier[j]]);
    }
    for (int x : cycle_vertices) {
      if (!alive[x]) throw std::runtime_error("cycle expansion repeated a deleted vertex");
      if (successor[x] == -1) successor[x] = forest_parent[x];
      if (successor[x] == -1) throw std::runtime_error("cycle vertex has no successor");
      result.outcome[x] = successor[x];
    }
    for (int x : cycle_vertices) {
      alive[x] = false;
      --remaining;
    }

    std::vector<int> next_frontier;
    for (int x : cycle_vertices) {
      if (forest_parent[x] != -1) remove_forest_edge(x);
      while (first_child[x] != -1) {
        const int child = first_child[x];
        remove_forest_edge(child);
        if (alive[child]) next_frontier.push_back(child);
      }
    }
    for (int root : frontier) frontier_index[root] = -1;
    frontier.swap(next_frontier);
  }
  const auto end = Clock::now();
  result.metrics.milliseconds =
      std::chrono::duration<double, std::milli>(end - begin).count();
  validate_outcome(market, result.outcome);
  return result;
}

// Static d<=2 characterization: only initial functional-graph cycle vertices trade.
static std::pair<std::vector<int>, double> run_static_d2(const Market& market) {
  if (market.max_d() > 2) throw std::runtime_error("static d=2 algorithm called on d>2");
  const int n = static_cast<int>(market.pref.size());
  const auto begin = Clock::now();
  std::vector<int> successor(n), outcome(n), seen(n, 0), position(n, -1), path;
  std::vector<char> processed(n, false), initial_cycle(n, false);
  for (int i = 0; i < n; ++i) successor[i] = market.pref[i][0];
  int token = 0;
  for (int start = 0; start < n; ++start) {
    if (processed[start]) continue;
    ++token;
    path.clear();
    int v = start;
    while (!processed[v] && seen[v] != token) {
      seen[v] = token;
      position[v] = static_cast<int>(path.size());
      path.push_back(v);
      v = successor[v];
    }
    if (seen[v] == token) {
      for (std::size_t j = static_cast<std::size_t>(position[v]); j < path.size(); ++j) {
        initial_cycle[path[j]] = true;
      }
    }
    for (int x : path) processed[x] = true;
  }
  for (int i = 0; i < n; ++i) outcome[i] = initial_cycle[i] ? successor[i] : i;
  const auto end = Clock::now();
  validate_outcome(market, outcome);
  return {outcome, std::chrono::duration<double, std::milli>(end - begin).count()};
}

static Market make_chain_d2(int n) {
  Market market{"chain_d2", std::vector<std::vector<int>>(n)};
  for (int i = 0; i + 1 < n; ++i) market.pref[i] = {i + 1, i};
  market.pref[n - 1] = {n - 1};
  return market;
}

static Market make_cascade_d3(int n) {
  Market market{"cascade_d3", std::vector<std::vector<int>>(n)};
  market.pref[0] = {0};
  int trigger = 0;
  for (int x = 1; x < n; x += 2) {
    if (x + 1 < n) {
      const int y = x + 1;
      market.pref[x] = {trigger, y, x};
      market.pref[y] = {x, y};
      trigger = x;
    } else {
      market.pref[x] = {trigger, x};
    }
  }
  return market;
}

static Market make_initial_cycles(int n, int requested_cycle_length) {
  Market market{"initial_cycles", std::vector<std::vector<int>>(n)};
  for (int begin = 0; begin < n; begin += requested_cycle_length) {
    const int end = std::min(n, begin + requested_cycle_length);
    const int length = end - begin;
    for (int i = begin; i < end; ++i) {
      if (length == 1) market.pref[i] = {i};
      else market.pref[i] = {begin + (i - begin + 1) % length, i};
    }
  }
  return market;
}

static Market make_random_market(int n, int d, std::uint64_t seed, bool hubs) {
  d = std::max(1, std::min(d, n));
  Market market{hubs ? "random_hubs" : "random_uniform",
                std::vector<std::vector<int>>(n)};
  std::mt19937_64 rng(seed);
  const int hub_count = std::max(2, static_cast<int>(std::sqrt(static_cast<double>(n))));
  for (int i = 0; i < n; ++i) {
    auto& list = market.pref[i];
    std::unordered_set<int> chosen;
    while (static_cast<int>(list.size()) < d - 1) {
      int candidate;
      if (hubs && (rng() % 10) < 8) candidate = static_cast<int>(rng() % hub_count);
      else candidate = static_cast<int>(rng() % n);
      if (candidate == i || chosen.count(candidate)) continue;
      chosen.insert(candidate);
      list.push_back(candidate);
    }
    list.push_back(i);
  }
  return market;
}

static std::vector<std::vector<int>> all_agent_lists_d3(int n, int owner) {
  std::vector<std::vector<int>> lists;
  lists.push_back({owner});
  for (int first = 0; first < n; ++first) {
    if (first == owner) continue;
    lists.push_back({first, owner});
  }
  for (int first = 0; first < n; ++first) {
    if (first == owner) continue;
    for (int second = 0; second < n; ++second) {
      if (second == owner || second == first) continue;
      lists.push_back({first, second, owner});
    }
  }
  return lists;
}

static std::uint64_t outcome_hash(const std::vector<int>& outcome) {
  std::uint64_t hash = 1469598103934665603ULL;
  for (int x : outcome) {
    hash ^= static_cast<std::uint64_t>(x + 1);
    hash *= 1099511628211ULL;
  }
  return hash;
}

static int self_test() {
  int tests = 0;
  for (int n = 2; n <= 24; ++n) {
    for (int d = 1; d <= std::min(5, n); ++d) {
      for (int seed = 0; seed < 50; ++seed) {
        Market market = make_random_market(n, d, 1000003ULL * seed + 97ULL * n + d, seed % 2);
        const auto round = run_round_rebuild(market);
        const auto oracle = run_one_cycle_oracle(market);
        if (round.outcome != oracle) throw std::runtime_error("cycle-order invariance test failed");
        const auto linear = run_linear_stack(market);
        if (round.outcome != linear.first) throw std::runtime_error("linear stack test failed");
        const auto frontier = run_frontier_lct(market);
        if (round.outcome != frontier.outcome) {
          throw std::runtime_error("frontier quotient test failed");
        }
        const auto parent_frontier = run_frontier_parent_parallel(market, 4);
        if (round.outcome != parent_frontier.outcome) {
          throw std::runtime_error("parallel parent-frontier test failed");
        }
        if (d <= 2) {
          const auto static_result = run_static_d2(market);
          if (round.outcome != static_result.first) throw std::runtime_error("d=2 theorem test failed");
        }
        ++tests;
      }
    }
  }
  for (int n = 2; n <= 100; ++n) {
    const auto chain = make_chain_d2(n);
    const auto round = run_round_rebuild(chain);
    const auto static_result = run_static_d2(chain);
    if (round.outcome != static_result.first || round.metrics.rounds != static_cast<std::size_t>(n)) {
      throw std::runtime_error("chain test failed");
    }
    const auto cascade = make_cascade_d3(n);
    const auto cascade_round = run_round_rebuild(cascade);
    const auto cascade_frontier = run_frontier_lct(cascade);
    if (cascade_frontier.outcome != cascade_round.outcome) {
      throw std::runtime_error("d=3 frontier cascade test failed");
    }
    const std::size_t expected_rounds = static_cast<std::size_t>(1 + n / 2);
    if (cascade_round.metrics.rounds != expected_rounds) {
      throw std::runtime_error("d=3 cascade test failed");
    }
    tests += 2;
  }
  // Exhaust every market with d<=3 through n=4: 4 + 125 + 10,000 profiles.
  for (int n = 2; n <= 4; ++n) {
    std::vector<std::vector<std::vector<int>>> choices(n);
    std::size_t profile_count = 1;
    for (int i = 0; i < n; ++i) {
      choices[i] = all_agent_lists_d3(n, i);
      profile_count *= choices[i].size();
    }
    for (std::size_t code = 0; code < profile_count; ++code) {
      Market market{"exhaustive_d3", std::vector<std::vector<int>>(n)};
      std::size_t remainder = code;
      for (int i = 0; i < n; ++i) {
        const std::size_t digit = remainder % choices[i].size();
        remainder /= choices[i].size();
        market.pref[i] = choices[i][digit];
      }
      const auto round = run_round_rebuild(market);
      const auto linear = run_linear_stack(market);
      const auto frontier = run_frontier_lct(market);
      const auto parent_frontier = run_frontier_parent_parallel(market, 4);
      if (round.outcome != linear.first || round.outcome != frontier.outcome ||
          round.outcome != parent_frontier.outcome) {
        throw std::runtime_error("exhaustive d=3 test failed");
      }
      ++tests;
    }
  }
  return tests;
}

static void emit_header(std::ostream& out) {
  out << "scenario,n,d,m,rounds,cycles,max_cycle,max_removed_round,vertex_scans,"
         "pointer_skips,max_pointer_skips_round,scan_over_m,runtime_ms,static_d2_ms,"
         "rebuild_over_static,linear_stack_ms,rebuild_over_linear,frontier_lct_ms,"
         "rebuild_over_frontier,frontier_over_linear,frontier_rounds,quotient_vertices,"
         "quotient_over_m,quotient_cycles,root_queries,path_queries,path_vertices,"
         "frontier_preference_skips,frontier_links,frontier_cuts,max_frontier,outcome_hash\n";
}

static void benchmark_one(const Market& market, std::ostream& out) {
  const auto run = run_round_rebuild(market);
  const auto linear = run_linear_stack(market);
  if (linear.first != run.outcome) throw std::runtime_error("linear benchmark mismatch");
  const auto frontier = run_frontier_lct(market);
  if (frontier.outcome != run.outcome) throw std::runtime_error("frontier benchmark mismatch");
  double static_ms = -1.0;
  double speedup = -1.0;
  if (market.max_d() <= 2) {
    const auto static_result = run_static_d2(market);
    if (static_result.first != run.outcome) throw std::runtime_error("d=2 benchmark mismatch");
    static_ms = static_result.second;
    if (static_ms > 0.0) speedup = run.metrics.milliseconds / static_ms;
  }
  const double scan_over_m = static_cast<double>(run.metrics.vertex_scans) /
                             static_cast<double>(run.metrics.m);
  out << market.name << ',' << run.metrics.n << ',' << market.max_d() << ',' << run.metrics.m
      << ',' << run.metrics.rounds << ',' << run.metrics.cycles << ','
      << run.metrics.max_cycle_length << ',' << run.metrics.max_removed_round << ','
      << run.metrics.vertex_scans << ',' << run.metrics.pointer_skips << ','
      << run.metrics.max_pointer_skips_round << ',' << std::fixed << std::setprecision(4)
      << scan_over_m << ',' << std::setprecision(3) << run.metrics.milliseconds << ',';
  if (static_ms < 0.0) out << ',';
  else out << static_ms << ',';
  if (speedup < 0.0) out << ',';
  else out << speedup << ',';
  out << linear.second << ',';
  if (linear.second <= 0.0) out << ',';
  else out << run.metrics.milliseconds / linear.second << ',';
  const double quotient_over_m = static_cast<double>(frontier.metrics.quotient_vertices) /
                                 static_cast<double>(run.metrics.m);
  out << frontier.metrics.milliseconds << ','
      << run.metrics.milliseconds / frontier.metrics.milliseconds << ','
      << frontier.metrics.milliseconds / linear.second << ',' << frontier.metrics.rounds << ','
      << frontier.metrics.quotient_vertices << ',' << quotient_over_m << ','
      << frontier.metrics.quotient_cycles << ',' << frontier.metrics.root_queries << ','
      << frontier.metrics.path_queries << ',' << frontier.metrics.path_vertices << ','
      << frontier.metrics.preference_skips << ',' << frontier.metrics.links << ','
      << frontier.metrics.cuts << ',' << frontier.metrics.max_frontier << ',';
  out << outcome_hash(run.outcome) << '\n';
}

static void run_suite(std::ostream& out) {
  emit_header(out);
  for (int n : {1000, 2000, 5000, 10000, 20000}) benchmark_one(make_chain_d2(n), out);
  for (int n : {1001, 2001, 5001, 10001, 20001}) benchmark_one(make_cascade_d3(n), out);
  for (int n : {10000, 100000, 500000}) benchmark_one(make_initial_cycles(n, 8), out);
  for (int n : {10000, 100000, 500000}) {
    benchmark_one(make_random_market(n, 3, 17, false), out);
    benchmark_one(make_random_market(n, 3, 17, true), out);
  }
  for (int d : {4, 8}) {
    for (int n : {10000, 100000, 500000}) {
      benchmark_one(make_random_market(n, d, 100 + d, false), out);
    }
  }
}

static void benchmark_parallel_market(const Market& market, const std::vector<int>& threads,
                                      std::ostream& out) {
  const auto rebuild = run_round_rebuild(market);
  const auto linear = run_linear_stack(market);
  if (linear.first != rebuild.outcome) throw std::runtime_error("parallel linear mismatch");
  std::vector<FrontierResult> runs;
  runs.reserve(threads.size());
  for (int worker_count : threads) {
    runs.push_back(run_frontier_parent_parallel(market, worker_count));
    if (runs.back().outcome != rebuild.outcome) {
      throw std::runtime_error("parallel frontier benchmark mismatch");
    }
  }
  const double one_worker_ms = runs.front().metrics.milliseconds;
  for (std::size_t index = 0; index < threads.size(); ++index) {
    const auto& metrics = runs[index].metrics;
    out << market.name << ',' << market.pref.size() << ',' << market.max_d() << ','
        << market.relevant_entries() << ',' << rebuild.metrics.rounds << ',' << threads[index]
        << ',' << std::fixed << std::setprecision(3) << metrics.milliseconds << ','
        << one_worker_ms / metrics.milliseconds << ','
        << rebuild.metrics.milliseconds / metrics.milliseconds << ','
        << linear.second / metrics.milliseconds << ',' << rebuild.metrics.milliseconds << ','
        << linear.second << ',' << metrics.quotient_vertices << ','
        << static_cast<double>(metrics.quotient_vertices) /
               static_cast<double>(market.relevant_entries())
        << ',' << metrics.root_parent_steps << ','
        << static_cast<double>(metrics.root_parent_steps) /
               static_cast<double>(std::max<std::size_t>(1, metrics.root_queries))
        << ',' << metrics.max_frontier << ',' << outcome_hash(runs[index].outcome) << '\n';
  }
}

static void run_parallel_scaling_suite(std::ostream& out) {
  out << "scenario,n,d,m,rounds,threads,parent_parallel_ms,speedup_over_1t,"
         "speedup_over_rebuild,speedup_over_linear,rebuild_ms,linear_ms,"
         "quotient_vertices,quotient_over_m,root_parent_steps,steps_per_root_query,"
         "max_frontier,outcome_hash\n";
  const std::vector<int> threads = {1, 2, 4, 8, 10};
  benchmark_parallel_market(make_chain_d2(20000), threads, out);
  benchmark_parallel_market(make_cascade_d3(20001), threads, out);
  benchmark_parallel_market(make_initial_cycles(500000, 8), threads, out);
  benchmark_parallel_market(make_random_market(500000, 3, 17, false), threads, out);
  benchmark_parallel_market(make_random_market(500000, 3, 17, true), threads, out);
  benchmark_parallel_market(make_random_market(500000, 8, 108, false), threads, out);
}

static void benchmark_ensemble_market(const Market& market, int seed, std::ostream& out) {
  const auto rebuild = run_round_rebuild(market);
  const auto linear = run_linear_stack(market);
  const auto lct = run_frontier_lct(market);
  const auto parent = run_frontier_parent_parallel(market, 10);
  if (linear.first != rebuild.outcome || lct.outcome != rebuild.outcome ||
      parent.outcome != rebuild.outcome) {
    throw std::runtime_error("ensemble benchmark mismatch");
  }
  out << market.name << ',' << seed << ',' << market.pref.size() << ',' << market.max_d()
      << ',' << market.relevant_entries() << ',' << rebuild.metrics.rounds << ','
      << rebuild.metrics.vertex_scans << ',' << std::fixed << std::setprecision(3)
      << rebuild.metrics.milliseconds << ',' << linear.second << ',' << lct.metrics.milliseconds
      << ',' << parent.metrics.milliseconds << ','
      << rebuild.metrics.milliseconds / lct.metrics.milliseconds << ','
      << rebuild.metrics.milliseconds / parent.metrics.milliseconds << ','
      << lct.metrics.milliseconds / linear.second << ','
      << parent.metrics.milliseconds / linear.second << ',' << lct.metrics.quotient_vertices
      << ',' << static_cast<double>(lct.metrics.quotient_vertices) /
                         static_cast<double>(market.relevant_entries())
      << ',' << parent.metrics.root_parent_steps << ','
      << static_cast<double>(parent.metrics.root_parent_steps) /
                         static_cast<double>(std::max<std::size_t>(1, parent.metrics.root_queries))
      << ',' << outcome_hash(rebuild.outcome) << '\n';
}

static void run_ensemble_suite(std::ostream& out) {
  out << "scenario,seed,n,d,m,rounds,vertex_scans,rebuild_ms,linear_ms,lct_ms,"
         "parent_10t_ms,rebuild_over_lct,rebuild_over_parent,lct_over_linear,"
         "parent_over_linear,quotient_vertices,quotient_over_m,root_parent_steps,"
         "steps_per_root_query,outcome_hash\n";
  for (int seed = 0; seed < 20; ++seed) {
    const std::uint64_t random_seed = 1000003ULL * static_cast<std::uint64_t>(seed) + 17ULL;
    benchmark_ensemble_market(make_random_market(100000, 3, random_seed, false), seed, out);
    benchmark_ensemble_market(make_random_market(100000, 3, random_seed, true), seed, out);
    benchmark_ensemble_market(make_random_market(100000, 8, random_seed, false), seed, out);
  }
}

#ifndef TTC_REFERENCE_LIBRARY_ONLY
int main(int argc, char** argv) {
  try {
    const int tests = self_test();
    std::cerr << "self_tests_passed=" << tests << '\n';
    if (argc == 2 && std::string(argv[1]) == "--test-only") {
      return 0;
    } else if (argc == 3 && std::string(argv[1]) == "--csv") {
      std::ofstream out(argv[2]);
      if (!out) throw std::runtime_error("could not open CSV output");
      run_suite(out);
      std::cerr << "benchmark_csv=" << argv[2] << '\n';
    } else if (argc == 3 && std::string(argv[1]) == "--scaling-csv") {
      std::ofstream out(argv[2]);
      if (!out) throw std::runtime_error("could not open scaling CSV output");
      run_parallel_scaling_suite(out);
      std::cerr << "scaling_csv=" << argv[2] << '\n';
    } else if (argc == 3 && std::string(argv[1]) == "--ensemble-csv") {
      std::ofstream out(argv[2]);
      if (!out) throw std::runtime_error("could not open ensemble CSV output");
      run_ensemble_suite(out);
      std::cerr << "ensemble_csv=" << argv[2] << '\n';
    } else {
      run_suite(std::cout);
    }
  } catch (const std::exception& error) {
    std::cerr << "error: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
#endif
