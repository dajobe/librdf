#!/bin/sh
# Check that rdfproc accepts the query result writers it advertises.

rdfproc=${RDFPROC:-./rdfproc}
query='SELECT ("sample" AS ?result_value) WHERE {}'

fail() {
  printf '%s\n' "rdfproc-results: $*" >&2
  exit 1
}

formats=$("$rdfproc" -r help) || fail 'could not list result formats'

check_format() {
  format=$1
  marker=$2

  printf '%s\n' "$formats" | grep -q "^[[:space:]]*${format}[[:space:]]" ||
    fail "$format missing from -r help"

  output=$("$rdfproc" -q -s memory -t '' -r "$format" test query sparql - "$query") ||
    fail "$format query failed"
  case $output in
    *"$marker"*) ;;
    *) fail "$format output did not contain $marker" ;;
  esac
}

check_format csv 'result_value'
check_format json '"bindings"'
check_format table 'sample'
check_format html '<table'
check_format xml '<sparql'

format=not-a-result-format
if output=$("$rdfproc" -q -s memory -t '' -r "$format" test query sparql - "$query" 2>&1); then
  fail "accepted unknown format $format"
fi
case $output in
  *"invalid argument \`$format'"*) ;;
  *) fail "unexpected diagnostic for $format: $output" ;;
esac
