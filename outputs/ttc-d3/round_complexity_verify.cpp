#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <vector>

struct Execution {
  std::vector<int> exit_round;
  int rounds = 0;
};

static Execution ttc_rounds(const std::vector<std::vector<int>>& preference) {
  const int n = static_cast<int>(preference.size());
  std::vector<char> live(n, true);
  Execution result{std::vector<int>(n, 0), 0};
  int remaining = n;

  while (remaining > 0) {
    ++result.rounds;
    std::vector<int> successor(n, -1);
    for (int v = 0; v < n; ++v) {
      if (!live[v]) continue;
      for (int house : preference[v]) {
        if (live[house]) {
          successor[v] = house;
          break;
        }
      }
      if (successor[v] < 0) throw std::runtime_error("missing live choice");
    }

    std::vector<char> cycle(n, false), finished(n, false);
    std::vector<int> visit(n, -1), position(n, -1), path;
    for (int start = 0; start < n; ++start) {
      if (!live[start] || finished[start]) continue;
      path.clear();
      int v = start;
      while (!finished[v] && visit[v] != start) {
        visit[v] = start;
        position[v] = static_cast<int>(path.size());
        path.push_back(v);
        v = successor[v];
      }
      if (visit[v] == start) {
        for (int i = position[v]; i < static_cast<int>(path.size()); ++i) {
          cycle[path[i]] = true;
        }
      }
      for (int x : path) finished[x] = true;
    }

    int removed = 0;
    for (int v = 0; v < n; ++v) {
      if (!cycle[v]) continue;
      live[v] = false;
      result.exit_round[v] = result.rounds;
      ++removed;
    }
    if (removed == 0) throw std::runtime_error("no cycle found");
    remaining -= removed;
  }
  return result;
}

static std::vector<std::vector<int>> d2_chain(int n) {
  std::vector<std::vector<int>> preference(n);
  for (int i = 0; i + 1 < n; ++i) preference[i] = {i + 1, i};
  preference[n - 1] = {n - 1};
  return preference;
}

static std::vector<std::vector<int>> hidden_d3_chain(int n) {
  std::vector<std::vector<int>> preference(n);
  const int blocker = n - 1;
  for (int i = 0; i + 1 < blocker; ++i) {
    preference[i] = {blocker, i + 1, i};
  }
  if (blocker > 0) preference[blocker - 1] = {blocker, blocker - 1};
  preference[blocker] = {blocker};
  return preference;
}

static std::vector<std::vector<int>> flat_d3_star(int n) {
  std::vector<std::vector<int>> preference(n);
  const int blocker = n - 1;
  for (int i = 0; i < blocker; ++i) preference[i] = {blocker, i};
  preference[blocker] = {blocker};
  return preference;
}

int main(int argc, char** argv) {
  try {
    const int maximum_n = argc > 1 ? std::stoi(argv[1]) : 500;
    for (int n = 2; n <= maximum_n; ++n) {
      const Execution d2 = ttc_rounds(d2_chain(n));
      const Execution hidden = ttc_rounds(hidden_d3_chain(n));
      const Execution flat = ttc_rounds(flat_d3_star(n));
      if (d2.rounds != n || hidden.rounds != n || flat.rounds != 2) {
        throw std::runtime_error("round theorem failed at n=" +
                                 std::to_string(n));
      }
      for (int i = 0; i < n; ++i) {
        if (d2.exit_round[i] != n - i) {
          throw std::runtime_error("d2 exit-round formula failed");
        }
      }
    }
    std::cout << "round-complexity constructions n=2.." << maximum_n
              << " passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "error: " << error.what() << '\n';
    return 1;
  }
}
