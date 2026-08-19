#!/usr/bin/env bash
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
output=${1:-"$here/benchmark-raw.csv"}
workers=${WORKERS:-"1 2 4 8"}
repetitions=${REPETITIONS:-5}

"$here/build.sh"
first=1
: > "$output"
for worker in $workers; do
  for family in uniform hub cycles; do
    for n in 10000 100000; do
      for ((rep=0; rep<repetitions; rep++)); do
        result=$(PARLAY_NUM_THREADS=$worker "$here/ttc_rc_bench" \
          --n "$n" --d 3 --seed "$((17+rep))" --family "$family" --compare)
        if (( first )); then
          printf 'rep,%s\n' "$(printf '%s\n' "$result" | head -1)" >> "$output"
          first=0
        fi
        printf '%d,%s\n' "$rep" "$(printf '%s\n' "$result" | tail -1)" >> "$output"
      done
    done
  done
done

if [[ -n ${REAL_MARKET:-} ]]; then
  for worker in $workers; do
    for ((rep=0; rep<repetitions; rep++)); do
      result=$(PARLAY_NUM_THREADS=$worker "$here/ttc_rc_bench" \
        --market-file "$REAL_MARKET" --compare)
      printf '%d,%s\n' "$rep" "$(printf '%s\n' "$result" | tail -1)" >> "$output"
    done
  done
fi

printf 'wrote %s\n' "$output"
