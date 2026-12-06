#!/usr/bin/env bash
#
# This file is part of Orchestrion.
#
# Copyright (C) 2026 Matthieu Hodgkinson
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program. If not, see <https://www.gnu.org/licenses/>.
#
# References of how pieces play as performed (a score of Rolls and the
# transcription of a recording of it), to see what a change of the code
# changes in them:
#
#   tools/performance_reference.sh <app> add <id> ...   a piece, from this
#                                                       machine's app data
#   tools/performance_reference.sh <app> [<id> ...]     render again (all by
#                                                       default)
#
# Each piece is a folder of testperformances/: its score (score.mxl) and
# transcription (performance.json), copied once by `add` (so that a new
# version in Rolls changes nothing until added again), and what the app plays
# of it, rendered offline (tools/run_testflow.sh --notes): played.notes.txt,
# each note where in the score its chord is, and when, how long and how loud
# it sounded; played.timing.txt, the time between strikes. Rendering writes them
# in place: `git diff testperformances` shows what changed, to be committed
# (accepted) or fixed. Exits with 1 if a reference changed, 2 if a piece
# couldn't be rendered. Pieces render several at once (JOBS, half the cores
# by default).
#
# <app>: as tools/run_testflow.sh takes it. Linux only.

set -euo pipefail

[ $# -ge 1 ] || { sed -n '/^# References/,/^# <app>/p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
APP=$1
shift
REPO=$(cd "$(dirname "$0")/.." && pwd)
REFS="$REPO/testperformances"

if [ "${1:-}" = add ]; then
    shift
    [ $# -ge 1 ] || { echo "add: which piece?"; exit 2; }
    case "$(uname)" in
        Darwin) DATA_HOME="$HOME/Library/Application Support" ;;
        *) DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share} ;;
    esac
    for id in "$@"; do
        found=""
        for app in OrchestrionDevelopment Orchestrion; do
            score="$DATA_HOME/$app/rolls/scores/$id.mxl"
            performance="$DATA_HOME/$app/performances/$id.json"
            if [ -f "$score" ] && [ -f "$performance" ]; then
                mkdir -p "$REFS/$id"
                cp "$score" "$REFS/$id/score.mxl"
                cp "$performance" "$REFS/$id/performance.json"
                echo "$id: from $DATA_HOME/$app"
                found=1
                break
            fi
        done
        [ -n "$found" ] || { echo "$id: no score and transcription of it in $DATA_HOME"; exit 2; }
    done
fi

if [ $# -eq 0 ]; then
    set -- $(cd "$REFS" && ls -d */ 2>/dev/null | tr -d /)
fi
[ $# -ge 1 ] || { echo "no pieces in $REFS"; exit 0; }

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
# Renders a piece into its references; 1 if it couldn't.
render() { # id
    local id=$1 app script data
    [ -f "$REFS/$id/score.mxl" ] || { echo "$id: not in $REFS"; return 1; }
    # The profile's data: the score, downloaded from Rolls, and its
    # transcription, for a development build and a release alike.
    data="$WORK/$id/data"
    for app in OrchestrionDevelopment Orchestrion; do
        mkdir -p "$data/$app/rolls/scores" "$data/$app/performances"
        cp "$REFS/$id/score.mxl" "$data/$app/rolls/scores/$id.mxl"
        cp "$REFS/$id/performance.json" "$data/$app/performances/$id.json"
        echo "{\"$id\": \"reference\"}" > "$data/$app/rolls/downloaded.json"
    done
    script="$WORK/$id/Play.js"
    cat > "$script" <<JS
/*
 * @testflow test
 */
var Orchestrion = require("steps/Orchestrion.js")

function main() {
    api.testflow.runTestCase({
        name: "Play $id",
        description: "The automatic player plays the piece as performed",
        steps: [
            {name: "Open", func: function() { Orchestrion.openRollsScore("$id") }},
            {name: "Play", func: function() {
                Orchestrion.togglePlay()
                api.testflow.sleep(1000)
                Orchestrion.waitUntilStopped()
            }}
        ]
    })
}
JS
    echo "$id: rendering"
    if ! TESTFLOW_TIMEOUT_S=${TESTFLOW_TIMEOUT_S:-1800} "$REPO/tools/run_testflow.sh" "$APP" "$script" \
            --data "$data" --notes "$WORK/$id/played" > "$WORK/$id/run.log" 2>&1; then
        echo "$id: couldn't be rendered"
        sed 's/^/    /' "$WORK/$id/run.log" | tail -20
        return 1
    fi
    mv "$WORK/$id/played.notes.txt" "$REFS/$id/played.notes.txt"
    mv "$WORK/$id/played.timing.txt" "$REFS/$id/played.timing.txt"
}

# Several at once, each rendering on a core or two.
JOBS=${JOBS:-$(( $(nproc) / 2 > 0 ? $(nproc) / 2 : 1 ))}
failed=0
for id in "$@"; do
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n || failed=1; done
    render "$id" &
done
while [ "$(jobs -rp | wc -l)" -gt 0 ]; do wait -n || failed=1; done
[ "$failed" -eq 0 ] || exit 2

if git -C "$REPO" diff --quiet -- "$REFS" && [ -z "$(git -C "$REPO" ls-files --others -- "$REFS")" ]; then
    echo "no reference changed"
else
    git -C "$REPO" status --short -- "$REFS"
    echo "references changed: git diff testperformances"
    exit 1
fi
