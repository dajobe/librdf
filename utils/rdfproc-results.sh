#!/bin/sh
# Check rdfproc query result writers and graph counts.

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

# Construct one triple from an empty input model.
graph_query='CONSTRUCT { <urn:s> <urn:p> <urn:o> } WHERE {}'
diagnostic=$("$rdfproc" -s memory -t '' test query sparql - "$graph_query" 2>&1 >/dev/null) ||
  fail "CONSTRUCT failed: $diagnostic"
case $diagnostic in
  *"Total 1 triples"*) ;;
  *) fail "unexpected result graph count: $diagnostic" ;;
esac

format=not-a-result-format
if output=$("$rdfproc" -q -s memory -t '' -r "$format" test query sparql - "$query" 2>&1); then
  fail "accepted unknown format $format"
fi
case $output in
  *"invalid argument \`$format'"*) ;;
  *) fail "unexpected diagnostic for $format: $output" ;;
esac
