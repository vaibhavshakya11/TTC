#include <algorithm>
#include <cstdint>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <vector>

// End-to-end verifier for the choice-chain reduction from unrestricted TTC
// to TTC with at most three relevant houses per agent.

struct Market {
  std::vector<std::vector<int>> preference;
};

static std::vector<int> ttc(const Market& market) {
  const int n = static_cast<int>(market.preference.size());
  std::vector<char> live(n, true);
  std::vector<int> allocation(n, -1);
  int remaining = n;

  while (remaining != 0) {
    std::vector<int> successor(n, -1), chosen_house(n, -1);
    for (int agent = 0; agent < n; ++agent) {
      if (!live[agent]) continue;
      for (int house : market.preference[agent]) {
        if (!live[house]) continue;
        chosen_house[agent] = house;
        successor[agent] = house;  // Agent and initially owned house share id.
        break;
      }
      if (successor[agent] == -1) {
        throw std::runtime_error("live agent has no live acceptable house");
      }
    }

    std::vector<char> in_cycle(n, false), done(n, false);
    std::vector<int> seen(n, -1), position(n, -1), path;
    for (int start = 0; start < n; ++start) {
      if (!live[start] || done[start]) continue;
      path.clear();
      int vertex = start;
      while (live[vertex] && !done[vertex] && seen[vertex] != start) {
        seen[vertex] = start;
        position[vertex] = static_cast<int>(path.size());
        path.push_back(vertex);
        vertex = successor[vertex];
      }
      if (live[vertex] && seen[vertex] == start) {
        for (int i = position[vertex]; i < static_cast<int>(path.size()); ++i) {
          in_cycle[path[i]] = true;
        }
      }
      for (int vertex_on_path : path) done[vertex_on_path] = true;
    }

    int removed_this_round = 0;
    for (int agent = 0; agent < n; ++agent) {
      if (!in_cycle[agent]) continue;
      allocation[agent] = chosen_house[agent];
      live[agent] = false;
      ++removed_this_round;
    }
    if (removed_this_round == 0) throw std::runtime_error("TTC made no progress");
    remaining -= removed_this_round;
  }
  return allocation;
}

struct SplitMarket {
  Market market;
  std::vector<std::vector<int>> chain;
  std::vector<int> public_owner;
};

static SplitMarket split_choices(const Market& original) {
  const int n = static_cast<int>(original.preference.size());
  SplitMarket result;
  result.chain.resize(n);
  result.public_owner.resize(n, -1);

  // Allocate at least one chain agent for every original vertex.  If r is the
  // number of houses above own, a vertex uses max(1,r-1) chain agents.
  int next_agent = 0;
  for (int vertex = 0; vertex < n; ++vertex) {
    const int alternatives =
        static_cast<int>(original.preference[vertex].size()) - 1;
    const int chain_length = std::max(1, alternatives - 1);
    result.chain[vertex].resize(chain_length);
    for (int& agent : result.chain[vertex]) agent = next_agent++;
    result.public_owner[vertex] = result.chain[vertex].back();
  }
  result.market.preference.resize(next_agent);

  for (int vertex = 0; vertex < n; ++vertex) {
    const auto& old_list = original.preference[vertex];
    const int alternatives = static_cast<int>(old_list.size()) - 1;
    const auto& chain = result.chain[vertex];

    if (alternatives <= 2) {
      auto& list = result.market.preference[chain[0]];
      for (int rank = 0; rank < alternatives; ++rank) {
        list.push_back(result.public_owner[old_list[rank]]);
      }
      list.push_back(chain[0]);
      continue;
    }

    result.market.preference[chain[0]] = {
        result.public_owner[old_list[0]],
        result.public_owner[old_list[1]], chain[0]};
    for (int index = 1; index < static_cast<int>(chain.size()); ++index) {
      result.market.preference[chain[index]] = {
          chain[index - 1], result.public_owner[old_list[index + 1]],
          chain[index]};
    }
  }
  return result;
}

static bool verify_instance(const Market& original, bool verbose = false) {
  const auto old_allocation = ttc(original);
  const auto split = split_choices(original);
  const auto new_allocation = ttc(split.market);

  for (int vertex = 0; vertex < static_cast<int>(original.preference.size()); ++vertex) {
    const auto& old_list = original.preference[vertex];
    const auto found = std::find(old_list.begin(), old_list.end(), old_allocation[vertex]);
    if (found == old_list.end()) throw std::runtime_error("allocation not in list");
    const int rank = static_cast<int>(found - old_list.begin());
    const int alternatives = static_cast<int>(old_list.size()) - 1;
    int receiving_agent = split.chain[vertex][0];
    if (alternatives > 2 && rank >= 2 && rank < alternatives) {
      receiving_agent = split.chain[vertex][rank - 1];
    } else if (rank == alternatives) {
      receiving_agent = split.public_owner[vertex];
    }
    const int expected_house = split.public_owner[old_allocation[vertex]];
    if (new_allocation[receiving_agent] != expected_house) {
      if (verbose) {
        std::cerr << "mismatch vertex=" << vertex << " rank=" << rank
                  << " receiver=" << receiving_agent
                  << " expected_house=" << expected_house
                  << " actual_house=" << new_allocation[receiving_agent] << '\n';
      }
      return false;
    }
  }

  for (int agent = 0; agent < static_cast<int>(split.market.preference.size()); ++agent) {
    if (split.market.preference[agent].size() > 3) {
      throw std::runtime_error("split list exceeds d=3");
    }
  }
  return true;
}

static std::vector<std::vector<int>> agent_profiles(int n, int owner) {
  std::vector<std::vector<int>> result;
  std::vector<int> prefix;
  std::vector<char> used(n, false);
  used[owner] = true;
  auto generate = [&](auto&& self) -> void {
    std::vector<int> list = prefix;
    list.push_back(owner);
    result.push_back(std::move(list));
    for (int house = 0; house < n; ++house) {
      if (used[house]) continue;
      used[house] = true;
      prefix.push_back(house);
      self(self);
      prefix.pop_back();
      used[house] = false;
    }
  };
  generate(generate);
  return result;
}

static void exhaustive(int n) {
  std::vector<std::vector<std::vector<int>>> profiles(n);
  for (int agent = 0; agent < n; ++agent) {
    profiles[agent] = agent_profiles(n, agent);
  }
  const std::uint64_t per_agent = profiles[0].size();
  std::uint64_t total = 1;
  for (int agent = 0; agent < n; ++agent) total *= per_agent;
  for (std::uint64_t code = 0; code < total; ++code) {
    std::uint64_t digits = code;
    Market market;
    market.preference.resize(n);
    for (int agent = 0; agent < n; ++agent) {
      market.preference[agent] = profiles[agent][digits % per_agent];
      digits /= per_agent;
    }
    if (!verify_instance(market, true)) {
      throw std::runtime_error("exhaustive counterexample at code " +
                               std::to_string(code));
    }
  }
  std::cout << "exhaustive n=" << n << " markets=" << total << " passed\n";
}

static Market random_market(int n, std::mt19937_64& random) {
  Market market;
  market.preference.resize(n);
  for (int agent = 0; agent < n; ++agent) {
    std::vector<int> alternatives;
    for (int house = 0; house < n; ++house) {
      if (house != agent) alternatives.push_back(house);
    }
    std::shuffle(alternatives.begin(), alternatives.end(), random);
    alternatives.resize(random() % n);
    alternatives.push_back(agent);
    market.preference[agent] = std::move(alternatives);
  }
  return market;
}

static void randomized(int maximum_n, std::uint64_t samples) {
  std::mt19937_64 random(0x5A17C4A1ULL);
  for (std::uint64_t sample = 0; sample < samples; ++sample) {
    const int n = 1 + static_cast<int>(random() % maximum_n);
    if (!verify_instance(random_market(n, random), true)) {
      throw std::runtime_error("random counterexample at sample " +
                               std::to_string(sample));
    }
  }
  std::cout << "random maximum_n=" << maximum_n << " markets=" << samples
            << " passed\n";
}

static void verify_ord_reduction(int maximum_n) {
  std::uint64_t cases = 0;
  for (int n = 2; n <= maximum_n; ++n) {
    for (int s = 0; s < n; ++s) {
      for (int t = 0; t < n; ++t) {
        if (s == t) continue;
        const int proxy = n;
        Market market;
        market.preference.resize(n + 1);
        for (int vertex = 0; vertex < n; ++vertex) {
          if (vertex == t) {
            market.preference[vertex] = {proxy, vertex};
          } else if (vertex + 1 < n) {
            market.preference[vertex] = {vertex + 1, vertex};
          } else {
            market.preference[vertex] = {vertex};
          }
        }
        market.preference[proxy] = {s, proxy};
        const auto allocation = ttc(market);
        const bool actual = allocation[proxy] == s;
        const bool expected = s < t;
        if (actual != expected) {
          throw std::runtime_error("ORD reduction counterexample n=" +
                                   std::to_string(n) + " s=" +
                                   std::to_string(s) + " t=" +
                                   std::to_string(t));
        }
        ++cases;
      }
    }
  }
  std::cout << "ORD reduction maximum_n=" << maximum_n << " cases=" << cases
            << " passed\n";
}

int main(int argc, char** argv) {
  try {
    const int exhaustive_n = argc > 1 ? std::stoi(argv[1]) : 3;
    const int random_n = argc > 2 ? std::stoi(argv[2]) : 100;
    const std::uint64_t samples = argc > 3 ? std::stoull(argv[3]) : 100000;
    const int ord_n = argc > 4 ? std::stoi(argv[4]) : 30;
    for (int n = 1; n <= exhaustive_n; ++n) exhaustive(n);
    randomized(random_n, samples);
    verify_ord_reduction(ord_n);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "error: " << error.what() << '\n';
    return 1;
  }
}
