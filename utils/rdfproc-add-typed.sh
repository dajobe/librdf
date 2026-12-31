#!/bin/sh
# Check the optional graph argument for typed literals using memory storage.

rdfproc=${RDFPROC:-./rdfproc}
subject=http://example.org/subject
predicate=http://example.org/predicate
datatype=http://www.w3.org/2001/XMLSchema#integer

fail() {
  printf '%s\n' "rdfproc-add-typed: $*" >&2
  exit 1
}

# Leave contexts disabled so an accidental context insertion fails.
"$rdfproc" -q -s memory -t '' test add-typed "$subject" "$predicate" 42 - "$datatype" ||
  fail 'could not add a typed literal without a graph'

check_context() {
  context=$1
  expected=$2

  output=$("$rdfproc" -c -s memory -t '' test add-typed "$subject" "$predicate" 42 - "$datatype" "$context" 2>&1) ||
    fail "could not add a typed literal to $context: $output"
  case $output in
    *"Added triple to context $expected") ;;
    *) fail "expected context $expected: $output" ;;
  esac
}

check_context http://example.org/graph '<http://example.org/graph>'
check_context _:graph '_:graph'
