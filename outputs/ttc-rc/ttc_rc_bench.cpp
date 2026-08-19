#define TTC_REFERENCE_LIBRARY_ONLY
#include "../ttc-prototype/ttc_bench.cpp"

#include <atomic>
#include <cstdlib>
#include <memory>
#include <tuple>

#include "../../external/rctree-queries/RCtrees/ternarizer.h"
#include "../../external/rctree-queries/RCtrees/RC.h"
#include "../../external/rctree-queries/RCtrees/RCdynamic.h"
#include "../../external/rctree-queries/RCtrees/incMST.h"

using RCIndex = long;
using RCData = long;
using RCCluster = cluster<RCIndex, RCData>;

struct RCMetrics {
  std::size_t rounds = 0;
  std::size_t quotient_vertices = 0;
  std::size_t preference_occurrences_deleted = 0;
  std::size_t representative_queries = 0;
  std::size_t representative_clusters_touched = 0;
  std::size_t compressed_segments = 0;
  std::size_t expanded_segment_clusters = 0;
  std::size_t cycle_vertices = 0;
  std::size_t links = 0;
  std::size_t cuts = 0;
  double initialization_ms = 0.0;
  double preference_ms = 0.0;
  double representatives_ms = 0.0;
  double quotient_ms = 0.0;
  double paths_ms = 0.0;
  double updates_ms = 0.0;
  double total_ms = 0.0;
};

struct RCResult {
  std::vector<int> outcome;
  RCMetrics metrics;
};

struct PreferenceOccurrence {
  int agent;
  std::size_t global_position;
};

// A static segment tree over all relevant occurrences.  Deleting a house
// clears all of its leaves.  Duplicate ancestor writes within a level are
// benign atomic stores of the same value; barriers between levels make the
// batch update deterministic.  Each first-live query takes O(log m) work/span.
class BatchPreferenceTree {
 public:
  explicit BatchPreferenceTree(const Market& market)
      : n_(static_cast<int>(market.pref.size())), offsets_(n_ + 1, 0),
        by_house_(n_), head_(n_, 0) {
    for (int agent = 0; agent < n_; ++agent) {
      offsets_[agent + 1] = offsets_[agent] + market.pref[agent].size();
    }
    entries_ = offsets_.back();
    base_ = 1;
    while (base_ < entries_) base_ <<= 1;
    live_ = std::make_unique<std::atomic<unsigned char>[]>(2 * base_);
    for (std::size_t node = 0; node < 2 * base_; ++node) live_[node].store(0);
    for (int agent = 0; agent < n_; ++agent) {
      head_[agent] = offsets_[agent];
      for (std::size_t position = 0; position < market.pref[agent].size(); ++position) {
        const std::size_t global = offsets_[agent] + position;
        live_[base_ + global].store(1);
        by_house_[market.pref[agent][position]].push_back({agent, global});
      }
    }
    for (std::size_t node = base_; node-- > 1;) {
      live_[node].store(static_cast<unsigned char>(
          live_[2 * node].load() | live_[2 * node + 1].load()));
    }
  }

  std::size_t entries() const { return entries_; }
  std::size_t head(int agent) const { return head_[agent]; }

  int current_house(int agent, const Market& market) const {
    return market.pref[agent][head_[agent] - offsets_[agent]];
  }

  void advance_changed(const parlay::sequence<int>& agents) {
    parlay::parallel_for(0, agents.size(), [&](std::size_t i) {
      const int agent = agents[i];
      const std::size_t next = first_live(head_[agent] + 1, offsets_[agent + 1]);
      if (next == entries_) throw std::runtime_error("live agent exhausted its preferences");
      head_[agent] = next;
    });
  }

  // Returns every occurrence of the deleted houses and clears the leaves.
  parlay::sequence<PreferenceOccurrence> delete_houses(
      const parlay::sequence<int>& houses) {
    auto counts = parlay::tabulate(houses.size(), [&](std::size_t i) {
      return by_house_[houses[i]].size();
    });
    auto scanned = parlay::scan(counts);
    const auto& offsets = scanned.first;
    parlay::sequence<PreferenceOccurrence> occurrences(scanned.second);
    parlay::parallel_for(0, houses.size(), [&](std::size_t i) {
      const auto& source = by_house_[houses[i]];
      parlay::parallel_for(0, source.size(), [&](std::size_t j) {
        occurrences[offsets[i] + j] = source[j];
      });
    });

    parlay::parallel_for(0, occurrences.size(), [&](std::size_t i) {
      live_[base_ + occurrences[i].global_position].store(0);
    });
    for (std::size_t stride = 2; stride <= base_; stride <<= 1) {
      parlay::parallel_for(0, occurrences.size(), [&](std::size_t i) {
        const std::size_t node = (base_ + occurrences[i].global_position) /
                                 stride;
        live_[node].store(static_cast<unsigned char>(
            live_[2 * node].load() | live_[2 * node + 1].load()));
      });
    }
    return occurrences;
  }

 private:
  int n_;
  std::vector<std::size_t> offsets_;
  std::vector<std::vector<PreferenceOccurrence>> by_house_;
  std::vector<std::size_t> head_;
  std::size_t entries_ = 0;
  std::size_t base_ = 1;
  std::unique_ptr<std::atomic<unsigned char>[]> live_;

  std::size_t first_live(std::size_t query_left, std::size_t query_right) const {
    return first_live_rec(1, 0, base_, query_left, query_right);
  }

  std::size_t first_live_rec(std::size_t node, std::size_t left,
                             std::size_t right, std::size_t query_left,
                             std::size_t query_right) const {
    if (right <= query_left || query_right <= left || !live_[node].load()) {
      return entries_;
    }
    if (right - left == 1) return left;
    const std::size_t middle = (left + right) / 2;
    const std::size_t answer =
        first_live_rec(2 * node, left, middle, query_left, query_right);
    if (answer != entries_) return answer;
    return first_live_rec(2 * node + 1, middle, right, query_left, query_right);
  }
};

class BatchRCTreeForest {
 public:
  explicit BatchRCTreeForest(int n, bool randomized)
      : n_(n), randomized_(randomized), ternarizer_(n, 0),
        vertex_mark_(std::make_unique<std::atomic<std::uint64_t>[]>(n)) {
    for (int i = 0; i < n_; ++i) vertex_mark_[i].store(0);
    parlay::sequence<std::tuple<RCIndex, RCIndex, RCData>> no_edges;
    create_base_clusters(clusters_, no_edges, static_cast<RCIndex>(3),
                         static_cast<RCIndex>(extra_tern_node_factor * n_));
    create_RC_tree(clusters_, static_cast<RCIndex>(n_), static_cast<RCData>(0),
                   [](RCData a, RCData b) { return a + b; }, randomized_, true);
  }

  ~BatchRCTreeForest() { deleteRCtree(clusters_); }

  parlay::sequence<RCCluster*> representatives(
      const parlay::sequence<int>& vertices, std::size_t& clusters_touched) {
    const std::uint64_t epoch = ++query_epoch_;
    auto new_paths = parlay::tabulate(vertices.size(), [&](std::size_t i) {
      parlay::sequence<RCCluster*> claimed;
      RCCluster* current = &clusters_[vertices[i]];
      while (current != nullptr) {
        std::uint64_t observed = current->query_epoch.load();
        bool won = false;
        while (observed != epoch) {
          if (current->query_epoch.compare_exchange_weak(observed, epoch)) {
            won = true;
            break;
          }
        }
        if (!won) break;
        claimed.push_back(current);
        current = current->parent.load();
      }
      return claimed;
    });
    auto marked = parlay::flatten(new_paths);
    clusters_touched += marked.size();
    auto level = parlay::filter(marked, [](RCCluster* item) {
      return item->parent.load() == nullptr;
    });
    parlay::parallel_for(0, level.size(), [&](std::size_t i) {
      level[i]->query_root = level[i];
    });
    while (!level.empty()) {
      auto children = parlay::flatten(parlay::tabulate(
          level.size(), [&](std::size_t i) {
            parlay::sequence<RCCluster*> result;
            RCCluster* parent = level[i];
            for (RCCluster* child : parent->children) {
              if (child != nullptr && child->parent.load() == parent &&
                  child->query_epoch.load() == epoch) {
                child->query_root = parent->query_root;
                result.push_back(child);
              }
            }
            return result;
          }));
      level = std::move(children);
    }
    return parlay::tabulate(vertices.size(), [&](std::size_t i) {
      RCCluster* result = clusters_[vertices[i]].query_root;
      if (result == nullptr || result->query_epoch.load() != epoch) {
        throw std::runtime_error("RC representative propagation failed");
      }
      return result;
    });
  }

  parlay::sequence<int> report_paths(
      const parlay::sequence<std::pair<int, int>>& paths,
      std::size_t& compressed_segments,
      std::size_t& expanded_clusters) {
    const std::uint64_t epoch = ++path_epoch_;
    auto nontrivial = parlay::filter(paths, [](const auto& path) {
      return path.first != path.second;
    });
    parlay::sequence<std::tuple<RCIndex, RCIndex, RCData>> query_edges =
        parlay::tabulate(nontrivial.size(), [&](std::size_t i) {
          return std::tuple<RCIndex, RCIndex, RCData>(
              nontrivial[i].first, nontrivial[i].second, 0);
        });
    parlay::sequence<RCCluster*> segments;
    parlay::sequence<std::pair<RCIndex, RCIndex>> compressed_edges;
    if (!query_edges.empty()) {
      auto compressed =
          createCompressedPathTree(clusters_, query_edges, true, &segments);
      compressed_edges = std::move(compressed.second);
    }
    if (compressed_edges.size() != segments.size()) {
      throw std::runtime_error("RC compressed path metadata size mismatch");
    }
    compressed_segments += segments.size();
    parlay::sequence<int> virtual_path_vertices;

    // The upstream routine returns the virtual tree spanning the query
    // endpoints.  Its extra branches are removed in parallel.  Quotient-cycle
    // paths occupy distinct forest components, so the remaining virtual edge
    // set is exactly the union of the requested paths.
    if (!compressed_edges.empty()) {
      auto raw_vertices = parlay::flatten(parlay::tabulate(
          compressed_edges.size(), [&](std::size_t i) {
            return parlay::sequence<RCIndex>{compressed_edges[i].first,
                                             compressed_edges[i].second};
          }));
      auto vertices = parlay::remove_duplicates_ordered(raw_vertices);
      const auto vertex_id = [&](RCIndex vertex) {
        return static_cast<int>(std::lower_bound(vertices.begin(), vertices.end(),
                                                 vertex) - vertices.begin());
      };
      auto edge_ids = parlay::tabulate(compressed_edges.size(), [&](std::size_t i) {
        return std::pair<int, int>(vertex_id(compressed_edges[i].first),
                                   vertex_id(compressed_edges[i].second));
      });
      auto degrees = parlay::tabulate<std::atomic<int>>(
          vertices.size(), [](std::size_t) { return 0; });
      auto removed = parlay::tabulate<std::atomic<unsigned char>>(
          compressed_edges.size(), [](std::size_t) {
            return static_cast<unsigned char>(0);
          });
      parlay::parallel_for(0, edge_ids.size(), [&](std::size_t i) {
        degrees[edge_ids[i].first].fetch_add(1);
        degrees[edge_ids[i].second].fetch_add(1);
      });
      auto terminal_vertices = parlay::remove_duplicates_ordered(
          parlay::flatten(parlay::tabulate(nontrivial.size(), [&](std::size_t i) {
            return parlay::sequence<RCIndex>{nontrivial[i].first,
                                             nontrivial[i].second};
          })));
      auto terminal = parlay::tabulate(vertices.size(), [&](std::size_t i) {
        return static_cast<char>(std::binary_search(
            terminal_vertices.begin(), terminal_vertices.end(), vertices[i]));
      });
      auto incidences = parlay::sort(parlay::flatten(parlay::tabulate(
          edge_ids.size(), [&](std::size_t i) {
            return parlay::sequence<std::pair<int, int>>{
                {edge_ids[i].first, static_cast<int>(i)},
                {edge_ids[i].second, static_cast<int>(i)}};
          })));
      auto incidence_begin = parlay::tabulate(vertices.size() + 1,
          [&](std::size_t i) {
            if (i == vertices.size()) return incidences.size();
            return static_cast<std::size_t>(std::lower_bound(
                incidences.begin(), incidences.end(),
                std::pair<int, int>(static_cast<int>(i), -1)) -
                incidences.begin());
          });
      parlay::sequence<int> leaves = parlay::filter(
          parlay::tabulate(vertices.size(), [](std::size_t i) {
            return static_cast<int>(i);
          }), [&](int vertex) {
            return !terminal[vertex] && degrees[vertex].load() <= 1;
          });
      while (!leaves.empty()) {
        leaves = parlay::flatten(parlay::tabulate(
            leaves.size(), [&](std::size_t i) {
              parlay::sequence<int> next;
              const int leaf = leaves[i];
              if (terminal[leaf] || degrees[leaf].load() != 1) return next;
              int live_edge = -1;
              for (std::size_t position = incidence_begin[leaf];
                   position < incidence_begin[leaf + 1]; ++position) {
                const int candidate = incidences[position].second;
                if (!removed[candidate].load()) {
                  live_edge = candidate;
                  break;
                }
              }
              if (live_edge == -1 || removed[live_edge].exchange(1)) return next;
              const auto [left, right] = edge_ids[live_edge];
              const int neighbor = left == leaf ? right : left;
              degrees[leaf].fetch_sub(1);
              const int old_degree = degrees[neighbor].fetch_sub(1);
              if (old_degree == 2 && !terminal[neighbor]) next.push_back(neighbor);
              return next;
            }));
      }
      auto kept = parlay::filter(
          parlay::tabulate(segments.size(), [](std::size_t i) { return i; }),
          [&](std::size_t i) { return !removed[i].load(); });
      virtual_path_vertices = parlay::flatten(parlay::tabulate(
          kept.size(), [&](std::size_t i) {
            parlay::sequence<int> owners;
            const auto& edge = compressed_edges[kept[i]];
            for (RCIndex endpoint : {edge.first, edge.second}) {
              const RCIndex owner = ternarizer_.get_owner(endpoint);
              if (owner >= 0 && owner < n_) owners.push_back(owner);
            }
            return owners;
          }));
      segments = parlay::tabulate(kept.size(), [&](std::size_t i) {
        return segments[kept[i]];
      });
    }
    if (std::getenv("TTC_RC_DEBUG") != nullptr && !nontrivial.empty()) {
      std::cerr << "virtual=";
      for (const auto& edge : compressed_edges)
        std::cerr << edge.first << '-' << edge.second << ':';
      std::cerr << " kept_segments=";
      for (RCCluster* segment : segments)
        std::cerr << segment->index << '/'
                  << !!(segment->adjacency.get_head()->state & base_edge) << '/'
                  << isBinary(segment) << ':';
      std::cerr << '\n';
    }

    parlay::sequence<int> candidates = parlay::flatten(parlay::tabulate(
        paths.size(), [&](std::size_t i) {
          parlay::sequence<int> endpoints;
          endpoints.push_back(paths[i].first);
          if (paths[i].second != paths[i].first) endpoints.push_back(paths[i].second);
          return endpoints;
        }));
    candidates.append(virtual_path_vertices);

    const auto boundary_owners = [&](RCCluster* segment) {
      RCCluster* left = nullptr;
      RCCluster* right = nullptr;
      if (segment->adjacency.get_head()->state & base_edge) {
        segment->find_endpoints(left, right);
      } else if (isBinary(segment)) {
        RCData left_value = 0;
        RCData right_value = 0;
        segment->find_boundary_vertices(left, left_value, right, right_value,
                                        static_cast<RCData>(0));
      }
      const int left_owner = left == nullptr
          ? -1 : static_cast<int>(ternarizer_.get_owner(left->index));
      const int right_owner = right == nullptr
          ? -1 : static_cast<int>(ternarizer_.get_owner(right->index));
      return std::pair<int, int>(left_owner, right_owner);
    };

    auto level = std::move(segments);
    while (!level.empty()) {
      expanded_clusters += level.size();
      auto contributions = parlay::tabulate(level.size(), [&](std::size_t i) {
        parlay::sequence<int> vertices;
        RCCluster* segment = level[i];
        const auto [left_owner, right_owner] = boundary_owners(segment);
        if (left_owner >= 0 && left_owner == right_owner) {
          // A path between two ternarized copies of one original vertex cannot
          // leave and re-enter that owner in an original forest.  Collapse the
          // entire dummy run without descending through degree-many base edges.
          vertices.push_back(left_owner);
          return vertices;
        }
        if (segment->adjacency.get_head()->state & base_edge) {
          if (left_owner >= 0 && left_owner < n_) vertices.push_back(left_owner);
          if (right_owner >= 0 && right_owner < n_) vertices.push_back(right_owner);
        } else if (isBinary(segment)) {
          // A compress cluster represents the two child path segments joined
          // at its contracted vertex.  That join vertex is an original path
          // vertex too; base-edge endpoints alone would omit it.  Ternarized
          // dummy vertices map back to the high-degree original they represent.
          const RCIndex owner = ternarizer_.get_owner(segment->index);
          if (owner >= 0 && owner < n_) vertices.push_back(owner);
        }
        return vertices;
      });
      auto new_vertices = parlay::flatten(contributions);
      candidates.append(new_vertices);
      level = parlay::flatten(parlay::tabulate(level.size(), [&](std::size_t i) {
        parlay::sequence<RCCluster*> children;
        RCCluster* segment = level[i];
        const auto [left_owner, right_owner] = boundary_owners(segment);
        if (isBinary(segment) &&
            !(left_owner >= 0 && left_owner == right_owner)) {
          for (RCCluster* child : segment->children) {
            if (isBinaryOrEdge(child)) children.push_back(child);
          }
        }
        return children;
      }));
    }

    return parlay::filter(candidates, [&](int vertex) {
      return vertex >= 0 && vertex < n_ &&
             vertex_mark_[vertex].exchange(epoch) != epoch;
    });
  }

  void update(const parlay::sequence<std::pair<int, int>>& delete_edges,
              const parlay::sequence<std::pair<int, int>>& add_edges) {
    if (!delete_edges.empty()) {
      parlay::sequence<std::pair<RCIndex, RCIndex>> original =
          parlay::tabulate(delete_edges.size(), [&](std::size_t i) {
            return std::pair<RCIndex, RCIndex>(delete_edges[i].first,
                                               delete_edges[i].second);
          });
      auto transformed = ternarizer_.delete_edges(std::move(original));
      if (!transformed.first.empty() || !transformed.second.empty()) {
        batchInsertEdge(transformed.first, transformed.second, clusters_,
                        static_cast<RCData>(0),
                        [](RCData a, RCData b) { return a + b; }, randomized_, true);
      }
    }
    if (!add_edges.empty()) {
      parlay::sequence<std::tuple<RCIndex, RCIndex, RCData>> original =
          parlay::tabulate(add_edges.size(), [&](std::size_t i) {
            return std::tuple<RCIndex, RCIndex, RCData>(
                add_edges[i].first, add_edges[i].second, 0);
          });
      auto transformed = ternarizer_.add_edges(original);
      if (!transformed.first.empty() || !transformed.second.empty()) {
        batchInsertEdge(transformed.first, transformed.second, clusters_,
                        static_cast<RCData>(0),
                        [](RCData a, RCData b) { return a + b; }, randomized_, true);
      }
    }
  }

 private:
  int n_;
  bool randomized_;
  ternarizer<RCIndex, RCData> ternarizer_;
  parlay::sequence<RCCluster> clusters_;
  std::uint64_t query_epoch_ = 0;
  std::uint64_t path_epoch_ = 0;
  std::unique_ptr<std::atomic<std::uint64_t>[]> vertex_mark_;
};

static parlay::sequence<char> functional_cycle_vertices(
    const parlay::sequence<int>& successor) {
  const std::size_t n = successor.size();
  parlay::sequence<int> jump = successor;
  std::size_t distance = 1;
  while (distance < n) {
    jump = parlay::tabulate(n, [&](std::size_t i) { return jump[jump[i]]; });
    distance <<= 1;
  }
  auto flags = parlay::tabulate<std::atomic<unsigned char>>(
      n, [](std::size_t) { return static_cast<unsigned char>(0); });
  parlay::parallel_for(0, n, [&](std::size_t i) { flags[jump[i]].store(1); });
  return parlay::tabulate(n, [&](std::size_t i) {
    return static_cast<char>(flags[i].load());
  });
}

struct PointerJumpResult {
  std::vector<int> outcome;
  std::size_t rounds = 0;
  std::size_t full_vertex_scans = 0;
  std::size_t live_vertices_scanned = 0;
  std::size_t pointer_doubling_steps = 0;
  double milliseconds = 0.0;
};

// Optimized sparse-list implementation of the published round-parallel TTC
// scheme: rebuild the live functional graph, find all cycle vertices by
// pointer doubling, and delete them simultaneously.
static PointerJumpResult run_round_pointer_jumping(const Market& market) {
  validate_market(market);
  const auto start = Clock::now();
  const int n = static_cast<int>(market.pref.size());
  PointerJumpResult result;
  result.outcome.assign(n, -1);
  std::vector<char> alive(n, true);
  std::vector<int> live_index(n, -1);
  BatchPreferenceTree preferences(market);
  int remaining = n;
  while (remaining > 0) {
    ++result.rounds;
    result.full_vertex_scans += static_cast<std::size_t>(n);
    auto live = parlay::filter(
        parlay::tabulate(static_cast<std::size_t>(n), [](std::size_t i) {
          return static_cast<int>(i);
        }), [&](int vertex) { return alive[vertex]; });
    result.live_vertices_scanned += live.size();
    parlay::parallel_for(0, live.size(), [&](std::size_t i) {
      live_index[live[i]] = static_cast<int>(i);
    });
    auto next = parlay::tabulate(live.size(), [&](std::size_t i) {
      const int house = preferences.current_house(live[i], market);
      const int index = live_index[house];
      if (index < 0 || index >= static_cast<int>(live.size())) {
        throw std::runtime_error("pointer-jumping baseline chose a dead house");
      }
      return index;
    });
    std::size_t distance = 1;
    while (distance < live.size()) {
      ++result.pointer_doubling_steps;
      auto doubled = parlay::tabulate(next.size(), [&](std::size_t i) {
        return next[next[i]];
      });
      next = std::move(doubled);
      distance <<= 1;
    }
    auto image = parlay::tabulate<std::atomic<unsigned char>>(
        live.size(), [](std::size_t) { return static_cast<unsigned char>(0); });
    parlay::parallel_for(0, live.size(), [&](std::size_t i) {
      image[next[i]].store(1);
    });
    auto cycle = parlay::filter(live, [&](int vertex) {
      return image[live_index[vertex]].load() != 0;
    });
    if (cycle.empty()) throw std::runtime_error("pointer-jumping found no TTC cycle");
    parlay::parallel_for(0, cycle.size(), [&](std::size_t i) {
      const int agent = cycle[i];
      result.outcome[agent] = preferences.current_house(agent, market);
      alive[agent] = false;
    });
    remaining -= static_cast<int>(cycle.size());
    auto deleted = preferences.delete_houses(cycle);
    auto changed = parlay::filter(deleted, [&](const PreferenceOccurrence& occurrence) {
      return alive[occurrence.agent] &&
             preferences.head(occurrence.agent) == occurrence.global_position;
    });
    auto changed_agents = parlay::tabulate(changed.size(), [&](std::size_t i) {
      return changed[i].agent;
    });
    preferences.advance_changed(changed_agents);
  }
  result.milliseconds = std::chrono::duration<double, std::milli>(
      Clock::now() - start).count();
  validate_outcome(market, result.outcome);
  return result;
}

static RCResult run_frontier_rc(const Market& market, bool randomized_rc = false) {
  validate_market(market);
  const int n = static_cast<int>(market.pref.size());
  RCResult result;
  result.outcome.assign(n, -1);
  std::vector<char> alive(n, true);
  std::vector<int> forest_parent(n, -1), successor(n, -1);

  const auto initialization_start = Clock::now();
  BatchPreferenceTree preferences(market);
  BatchRCTreeForest forest(n, randomized_rc);
  parlay::sequence<int> frontier = parlay::tabulate(n, [](std::size_t i) {
    return static_cast<int>(i);
  });
  result.metrics.initialization_ms = std::chrono::duration<double, std::milli>(
      Clock::now() - initialization_start).count();

  int remaining = n;
  const auto algorithm_start = Clock::now();
  while (remaining > 0) {
    if (frontier.empty()) throw std::runtime_error("nonempty RC market has empty frontier");
    ++result.metrics.rounds;
    result.metrics.quotient_vertices += frontier.size();

    const auto preference_start = Clock::now();
    parlay::parallel_for(0, frontier.size(), [&](std::size_t i) {
      const int root = frontier[i];
      if (!alive[root] || forest_parent[root] != -1) {
        throw std::runtime_error("RC frontier invariant violated");
      }
      successor[root] = preferences.current_house(root, market);
    });
    result.metrics.preference_ms += std::chrono::duration<double, std::milli>(
        Clock::now() - preference_start).count();

    const auto representatives_start = Clock::now();
    const std::size_t k = frontier.size();
    parlay::sequence<int> representative_queries(2 * k);
    parlay::parallel_for(0, k, [&](std::size_t i) {
      representative_queries[i] = frontier[i];
      representative_queries[k + i] = successor[frontier[i]];
    });
    auto representatives = forest.representatives(
        representative_queries, result.metrics.representative_clusters_touched);
    result.metrics.representative_queries += representative_queries.size();
    parlay::parallel_for(0, k, [&](std::size_t i) {
      representatives[i]->tiebreak.store(static_cast<RCIndex>(i));
    });
    parlay::sequence<int> quotient_next = parlay::tabulate(k, [&](std::size_t i) {
      const RCIndex owner = representatives[k + i]->tiebreak.load();
      if (owner < 0 || owner >= static_cast<RCIndex>(k)) {
        throw std::runtime_error("RC component is missing its frontier root");
      }
      return static_cast<int>(owner);
    });
    result.metrics.representatives_ms += std::chrono::duration<double, std::milli>(
        Clock::now() - representatives_start).count();

    const auto quotient_start = Clock::now();
    auto quotient_cycle = functional_cycle_vertices(quotient_next);
    auto cycle_indices = parlay::filter(
        parlay::tabulate(k, [](std::size_t i) { return static_cast<int>(i); }),
        [&](int i) { return quotient_cycle[i]; });
    result.metrics.quotient_ms += std::chrono::duration<double, std::milli>(
        Clock::now() - quotient_start).count();

    const auto paths_start = Clock::now();
    auto paths = parlay::tabulate(cycle_indices.size(), [&](std::size_t i) {
      const int quotient_index = cycle_indices[i];
      const int root = frontier[quotient_index];
      const int target_root = frontier[quotient_next[quotient_index]];
      return std::pair<int, int>(successor[root], target_root);
    });
    auto cycle_vertices = forest.report_paths(
        paths, result.metrics.compressed_segments,
        result.metrics.expanded_segment_clusters);
    if (std::getenv("TTC_RC_DEBUG") != nullptr) {
      std::cerr << "round=" << result.metrics.rounds << " frontier=";
      for (int vertex : frontier) std::cerr << vertex << ':';
      std::cerr << " quotient_next=";
      for (int vertex : quotient_next) std::cerr << vertex << ':';
      std::cerr << " cycle_indices=";
      for (int vertex : cycle_indices) std::cerr << vertex << ':';
      std::cerr << " paths=";
      for (const auto& path : paths) std::cerr << path.first << '-' << path.second << ':';
      std::cerr << " expanded=";
      for (int vertex : cycle_vertices) std::cerr << vertex << ':';
      std::cerr << '\n';
    }
    if (cycle_vertices.empty()) throw std::runtime_error("RC quotient had no expanded cycle");
    result.metrics.cycle_vertices += cycle_vertices.size();
    result.metrics.paths_ms += std::chrono::duration<double, std::milli>(
        Clock::now() - paths_start).count();

    parlay::parallel_for(0, cycle_vertices.size(), [&](std::size_t i) {
      const int vertex = cycle_vertices[i];
      const int choice = forest_parent[vertex] == -1 ? successor[vertex]
                                                      : forest_parent[vertex];
      if (!alive[vertex] || choice < 0) {
        throw std::runtime_error("invalid RC cycle expansion");
      }
      result.outcome[vertex] = choice;
      alive[vertex] = false;
    });
    remaining -= static_cast<int>(cycle_vertices.size());

    const auto update_start = Clock::now();
    auto deleted_occurrences = preferences.delete_houses(cycle_vertices);
    result.metrics.preference_occurrences_deleted += deleted_occurrences.size();
    auto changed_occurrences = parlay::filter(
        deleted_occurrences, [&](const PreferenceOccurrence& occurrence) {
          return alive[occurrence.agent] &&
                 preferences.head(occurrence.agent) == occurrence.global_position;
        });
    parlay::sequence<int> next_frontier =
        parlay::tabulate(changed_occurrences.size(), [&](std::size_t i) {
          return changed_occurrences[i].agent;
        });

    auto cycle_parent_deletions = parlay::filter(
        parlay::tabulate(cycle_vertices.size(), [&](std::size_t i) {
          const int vertex = cycle_vertices[i];
          return std::pair<int, int>(vertex, forest_parent[vertex]);
        }), [](const auto& edge) { return edge.second != -1; });
    auto child_deletions = parlay::filter(
        parlay::tabulate(next_frontier.size(), [&](std::size_t i) {
          const int child = next_frontier[i];
          return std::pair<int, int>(child, forest_parent[child]);
        }), [](const auto& edge) { return edge.second != -1; });
    parlay::sequence<std::pair<int, int>> delete_edges = cycle_parent_deletions;
    delete_edges.append(child_deletions);
    result.metrics.cuts += delete_edges.size();

    parlay::parallel_for(0, delete_edges.size(), [&](std::size_t i) {
      forest_parent[delete_edges[i].first] = -1;
    });
    preferences.advance_changed(next_frontier);

    auto add_edges = parlay::filter(
        parlay::tabulate(k, [&](std::size_t i) {
          const int root = frontier[i];
          if (quotient_cycle[i] || !alive[root] || !alive[successor[root]]) {
            return std::pair<int, int>(-1, -1);
          }
          return std::pair<int, int>(root, successor[root]);
        }), [](const auto& edge) { return edge.first != -1; });
    parlay::parallel_for(0, add_edges.size(), [&](std::size_t i) {
      forest_parent[add_edges[i].first] = add_edges[i].second;
    });
    result.metrics.links += add_edges.size();
    forest.update(delete_edges, add_edges);
    frontier = std::move(next_frontier);
    result.metrics.updates_ms += std::chrono::duration<double, std::milli>(
        Clock::now() - update_start).count();
  }
  result.metrics.total_ms = std::chrono::duration<double, std::milli>(
      Clock::now() - algorithm_start).count();
  if (std::getenv("TTC_RC_DEBUG") != nullptr) {
    const auto expected = run_linear_stack(market).first;
    if (expected != result.outcome) {
      for (int i = 0; i < n; ++i) {
        std::cerr << "agent=" << i << " pref=";
        for (int house : market.pref[i]) std::cerr << house << ':';
        std::cerr << " expected=" << expected[i]
                  << " actual=" << result.outcome[i] << '\n';
      }
    }
  }
  validate_outcome(market, result.outcome);
  return result;
}

static int rc_self_test() {
  int tests = 0;
  for (int n = 2; n <= 24; ++n) {
    for (int d = 1; d <= std::min(5, n); ++d) {
      for (int seed = 0; seed < 50; ++seed) {
        Market market = make_random_market(
            n, d, 1000003ULL * seed + 97ULL * n + d, seed % 2);
        const auto expected = run_linear_stack(market).first;
        const auto actual = run_frontier_rc(market);
        if (expected != actual.outcome) throw std::runtime_error("RC random test failed");
        ++tests;
        if (seed < 5) {
          const auto randomized = run_frontier_rc(market, true);
          if (expected != randomized.outcome) {
            throw std::runtime_error("randomized RC schedule test failed");
          }
          const auto pointer = run_round_pointer_jumping(market);
          if (expected != pointer.outcome) {
            throw std::runtime_error("pointer-jumping baseline test failed");
          }
          ++tests;
        }
      }
    }
  }
  for (int n = 2; n <= 80; ++n) {
    for (const Market& market : {make_chain_d2(n), make_cascade_d3(n)}) {
      const auto expected = run_linear_stack(market).first;
      const auto actual = run_frontier_rc(market);
      if (expected != actual.outcome) throw std::runtime_error("RC adversarial test failed");
      ++tests;
    }
  }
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
      const auto expected = run_linear_stack(market).first;
      const auto actual = run_frontier_rc(market);
      if (expected != actual.outcome) {
        throw std::runtime_error("exhaustive RC d=3 test failed");
      }
      ++tests;
    }
  }
  return tests;
}

static void print_rc_result(const Market& market, const RCResult& result,
                            bool compare_baselines) {
  const auto linear = run_linear_stack(market);
  double pointer_ms = -1.0;
  double rebuild_ms = -1.0;
  double lct_ms = -1.0;
  std::size_t pointer_rounds = 0;
  std::size_t pointer_full_scans = 0;
  std::size_t pointer_live_scans = 0;
  std::size_t pointer_steps = 0;
  if (compare_baselines) {
    const auto pointer = run_round_pointer_jumping(market);
    const auto rebuild = run_round_rebuild(market);
    const auto lct = run_frontier_lct(market);
    if (pointer.outcome != result.outcome || rebuild.outcome != result.outcome ||
        lct.outcome != result.outcome) {
      throw std::runtime_error("baseline outcome differs from RC outcome");
    }
    pointer_ms = pointer.milliseconds;
    rebuild_ms = rebuild.metrics.milliseconds;
    lct_ms = lct.metrics.milliseconds;
    pointer_rounds = pointer.rounds;
    pointer_full_scans = pointer.full_vertex_scans;
    pointer_live_scans = pointer.live_vertices_scanned;
    pointer_steps = pointer.pointer_doubling_steps;
  }
  const double rc_e2e = result.metrics.initialization_ms + result.metrics.total_ms;
  std::cout << "scenario,n,d,m,rounds,workers,rc_e2e_ms,total_ms,init_ms,"
               "linear_ms,pointer_ms,rebuild_ms,lct_ms,linear_over_rc,"
               "pointer_over_rc,rebuild_over_rc,lct_over_rc,pointer_rounds,"
               "pointer_full_scans,pointer_live_scans,pointer_steps,"
               "quotient_vertices,representative_queries,"
               "representative_clusters,compressed_segments,expanded_clusters,"
               "cycle_vertices,links,cuts,preference_ms,representatives_ms,"
               "quotient_ms,paths_ms,updates_ms,outcome_hash\n";
  std::cout << market.name << ',' << market.pref.size() << ',' << market.max_d()
            << ',' << market.relevant_entries() << ',' << result.metrics.rounds
            << ',' << parlay::internal::init_num_workers() << ',' << std::fixed
            << std::setprecision(3) << rc_e2e << ',' << result.metrics.total_ms
            << ',' << result.metrics.initialization_ms << ',' << linear.second
            << ',' << pointer_ms << ',' << rebuild_ms << ',' << lct_ms << ','
            << linear.second / rc_e2e << ','
            << (pointer_ms < 0 ? -1.0 : pointer_ms / rc_e2e) << ','
            << (rebuild_ms < 0 ? -1.0 : rebuild_ms / rc_e2e) << ','
            << (lct_ms < 0 ? -1.0 : lct_ms / rc_e2e) << ','
            << pointer_rounds << ',' << pointer_full_scans << ','
            << pointer_live_scans << ',' << pointer_steps << ','
            << result.metrics.quotient_vertices << ','
            << result.metrics.representative_queries << ','
            << result.metrics.representative_clusters_touched << ','
            << result.metrics.compressed_segments << ','
            << result.metrics.expanded_segment_clusters << ','
            << result.metrics.cycle_vertices << ',' << result.metrics.links << ','
            << result.metrics.cuts << ',' << result.metrics.preference_ms << ','
            << result.metrics.representatives_ms << ',' << result.metrics.quotient_ms
            << ',' << result.metrics.paths_ms << ',' << result.metrics.updates_ms
            << ',' << outcome_hash(result.outcome) << '\n';
}

static Market load_market(const std::string& path) {
  std::ifstream input(path);
  if (!input) throw std::runtime_error("cannot open market file: " + path);
  int n = 0;
  if (!(input >> n) || n <= 0) throw std::runtime_error("invalid market size");
  Market market{"file", std::vector<std::vector<int>>(n)};
  for (int agent = 0; agent < n; ++agent) {
    int length = 0;
    if (!(input >> length) || length <= 0 || length > n) {
      throw std::runtime_error("invalid preference-list length");
    }
    market.pref[agent].resize(length);
    for (int& house : market.pref[agent]) {
      if (!(input >> house)) throw std::runtime_error("truncated market file");
    }
  }
  std::string trailing;
  if (input >> trailing) throw std::runtime_error("trailing data in market file");
  validate_market(market);
  return market;
}

static Market make_high_degree_path(int n) {
  if (n < 5) throw std::runtime_error("starpath requires n>=5");
  Market market{"starpath", std::vector<std::vector<int>>(n)};
  const int sentinel = n - 1;
  market.pref[0] = {1, 0};
  market.pref[1] = {sentinel, 2, 1};
  for (int agent = 2; agent < sentinel; ++agent) market.pref[agent] = {0, agent};
  market.pref[sentinel] = {sentinel};
  return market;
}

int main(int argc, char** argv) {
  try {
    if (argc == 2 && std::string(argv[1]) == "--test-only") {
      const int tests = rc_self_test();
      std::cerr << "rc_self_tests_passed=" << tests << '\n';
      return 0;
    }
    int n = 100000;
    int d = 3;
    std::uint64_t seed = 17;
    std::string family = "uniform";
    std::string market_file;
    bool compare_baselines = false;
    for (int i = 1; i < argc; ++i) {
      const std::string argument = argv[i];
      if (argument == "--n" && i + 1 < argc) n = std::stoi(argv[++i]);
      else if (argument == "--d" && i + 1 < argc) d = std::stoi(argv[++i]);
      else if (argument == "--seed" && i + 1 < argc) seed = std::stoull(argv[++i]);
      else if (argument == "--family" && i + 1 < argc) family = argv[++i];
      else if (argument == "--market-file" && i + 1 < argc) market_file = argv[++i];
      else if (argument == "--compare") compare_baselines = true;
      else throw std::runtime_error("unknown or incomplete argument: " + argument);
    }
    Market market;
    if (!market_file.empty()) market = load_market(market_file);
    else if (family == "uniform") market = make_random_market(n, d, seed, false);
    else if (family == "hub") market = make_random_market(n, d, seed, true);
    else if (family == "chain") market = make_chain_d2(n);
    else if (family == "cascade") market = make_cascade_d3(n);
    else if (family == "cycles") market = make_initial_cycles(n, std::max(2, d));
    else if (family == "starpath") market = make_high_degree_path(n);
    else throw std::runtime_error("unknown family");
    market.name = market_file.empty() ? family : "preflib-netflix";
    print_rc_result(market, run_frontier_rc(market), compare_baselines);
  } catch (const std::exception& error) {
    std::cerr << "error: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
