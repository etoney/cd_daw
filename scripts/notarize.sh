#!/bin/bash
# Notarizes one file with Apple and waits for the answer, riding out Apple's notary service timing out now and then
# (builds 73 and 82 lost a 2-hour Mac job to one timed-out request). Writes Apple's final answer (JSON) to $2.
#   scripts/notarize.sh <file.zip|.pkg> <answer.json>
# Needs NOTARY_KEY_P8 (base64 of the .p8), NOTARY_KEY_ID, NOTARY_ISSUER_ID.
set -uo pipefail
FILE="$1"; ANSWER="$2"
KEY="$RUNNER_TEMP/notary-$$.p8"; echo "$NOTARY_KEY_P8" | base64 --decode > "$KEY"
AUTH=(--key "$KEY" --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER_ID")
ERR="$RUNNER_TEMP/notary-$$.err"
SUB=""
done_ok=0
for try in 1 2 3 4; do
  if [ -z "$SUB" ]; then
    # send it (once it's accepted for checking, its id is kept and only waited on from then on)
    if xcrun notarytool submit "$FILE" "${AUTH[@]}" --wait --timeout 30m --output-format json > "$ANSWER" 2> "$ERR"; then done_ok=1; break; fi
    cat "$ERR"
    SUB=$(python3 -c "import json,sys; print(json.load(open(sys.argv[1])).get('id',''))" "$ANSWER" 2>/dev/null || true)
    [ -n "$SUB" ] || SUB=$(grep -oE 'submissions/[0-9a-f-]{36}' "$ERR" | head -1 | cut -d/ -f2 || true)
  else
    if xcrun notarytool wait "$SUB" "${AUTH[@]}" --timeout 30m --output-format json > "$ANSWER" 2> "$ERR"; then done_ok=1; break; fi
    cat "$ERR"
  fi
  # a finished answer (Invalid, Rejected) is final: no point asking again
  ST=$(python3 -c "import json,sys; print(json.load(open(sys.argv[1])).get('status',''))" "$ANSWER" 2>/dev/null || true)
  if [ -n "$ST" ] && [ "$ST" != "In Progress" ]; then done_ok=1; break; fi
  echo "::warning::Apple's notary service didn't answer (try $try${SUB:+, submission $SUB}); trying again in a minute"
  sleep 60
done
cat "$ANSWER"; echo
STATUS=$(python3 -c "import json,sys; print(json.load(open(sys.argv[1])).get('status',''))" "$ANSWER" 2>/dev/null || true)
if [ "$done_ok" != 1 ] || [ "$STATUS" != "Accepted" ]; then
  ID2=$(python3 -c "import json,sys; print(json.load(open(sys.argv[1])).get('id',''))" "$ANSWER" 2>/dev/null || true)
  [ -n "${ID2:-$SUB}" ] && xcrun notarytool log "${ID2:-$SUB}" "${AUTH[@]}" || true
  rm -f "$KEY" "$ERR"
  echo "::error::notarization of $(basename "$FILE"): ${STATUS:-no answer from Apple}"
  exit 1
fi
rm -f "$KEY" "$ERR"
