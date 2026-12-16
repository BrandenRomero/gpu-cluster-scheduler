#!/bin/sh
set -eu
export LC_ALL=C
tmp=$(mktemp -d)
trap 'rm -r "$tmp"' EXIT

assert_equal() {
    if [ "$1" != "$2" ]; then
        printf 'FAIL %s\nExpected: %s\nActual:   %s\n' "$3" "$2" "$1" >&2
        exit 1
    fi
}

hand_trace() {
    ./scheduler workloads/hand.txt "$1" --gpus 1 |
        awk '/^G[0-9]+ / {print $2, $3, $4}'
}

# These expected schedules and means were calculated by hand.
assert_equal "$(hand_trace fcfs)" 'P1 0 7
P2 7 11
P3 11 12
P4 12 16
idle 16 20
P5 20 22' 'FCFS trace'
assert_equal "$(hand_trace sjf)" 'P1 0 7
P3 7 8
P2 8 12
P4 12 16
idle 16 20
P5 20 22' 'SJF trace'
assert_equal "$(hand_trace srtf)" 'P1 0 2
P2 2 4
P3 4 5
P2 5 7
P4 7 11
P1 11 16
idle 16 20
P5 20 22' 'SRTF trace'

assert_equal "$(./scheduler workloads/hand.txt fcfs --gpus 1 --csv)" \
    'fcfs,1,0,3.800,7.400,3.800,3,5,22,227.273' 'FCFS metrics'
assert_equal "$(./scheduler workloads/hand.txt sjf --gpus 1 --csv)" \
    'sjf,1,0,3.200,6.800,3.200,3,5,22,227.273' 'SJF metrics'
assert_equal "$(./scheduler workloads/hand.txt srtf --gpus 1 --csv)" \
    'srtf,1,0,2.400,6.000,0.400,5,5,22,227.273' 'SRTF metrics'
printf 'PASS three hand-calculated traces and all metrics\n'

printf 'Sleep 0 1 2 0\n' > "$tmp/io.txt"
assert_equal "$(./scheduler "$tmp/io.txt" fcfs --gpus 1 --csv)" \
    'fcfs,1,0,0.000,4.000,0.000,0,1,4,250.000' 'I/O blocks without adding ready time'
for policy in fcfs sjf srtf rr mlfq priority lottery; do
    ./scheduler workloads/mixed.txt "$policy" --gpus 2 |
        awk '/^G[0-9]+ / && $2 != "idle" {
            for (i = $3; i < $4; ++i) if (seen[$2, i]++) exit 1
        }'
done
printf 'PASS blocked I/O and no simultaneous dispatch of the same job\n'

./scheduler-broken workloads/starvation.txt mlfq --gpus 1 --limit 200 > "$tmp/broken.txt"
./scheduler workloads/starvation.txt mlfq --gpus 1 --limit 200 > "$tmp/fixed.txt"
./scheduler workloads/starvation.txt priority --gpus 1 --limit 200 > "$tmp/priority.txt"
assert_equal "$(awk '$1 == "Low" {print $2, $5}' "$tmp/broken.txt")" '6 -1' 'broken MLFQ starves Low'
assert_equal "$(awk '$1 == "Low" {print $2, $5}' "$tmp/priority.txt")" '6 -1' 'strict priority starves Low'
awk '$1 == "Low" { if ($2 == 18 && $5 > 0 && $5 < 200) ok = 1 } END { exit !ok }' "$tmp/fixed.txt"
printf 'PASS reproducible starvation and MLFQ repair\n'

./scheduler lottery-check |
    awk -F, '$1 == 1000000 { error = $7 < 0 ? -$7 : $7; if (error > 0.2) bad = 1; ++n }
        END { exit (bad || n != 3) }'
printf 'Bad 0 -1 0 0\n' > "$tmp/bad.txt"
if ./scheduler "$tmp/bad.txt" fcfs > /dev/null 2>&1; then
    printf 'FAIL invalid burst was accepted\n' >&2
    exit 1
fi
printf 'PASS lottery accuracy and invalid input handling\n'
