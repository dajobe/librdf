# Redland librdf RDF API Library

[Dave Beckett](https://www.dajobe.org/)

## Overview

[Redland librdf](http://librdf.org/) is a library that provides a high-level
interface for the Resource Description Framework (RDF) allowing the RDF graph to
be parsed from XML, stored, queried and manipulated. Redland librdf implements
each of the RDF concepts in its own class via an object based API, reflected
into the language APIs, currently C#, Java, Perl, PHP, Python, Ruby and Tcl.
Several classes providing functionality such as for parsers, storage are built
as modules that can be loaded at compile or run-time as required.

This is a mature and stable RDF library developed since 2000 used in multiple
projects. See the [FAQS](https://librdf.org/FAQS.html) for general information
and the [GitHub issues for Redland](https://github.com/dajobe/librdf/issues) for
known bugs and issues. A summary of the changes can be found in the
[NEWS](https://librdf.org/NEWS.html) file, detailed API changes in the [release
notes](https://librdf.org/RELEASE.html) and file-by-file changes in the
Subversion [ChangeLog](https://librdf.org/ChangeLog).

Redland librdf provides:

- A modular, [object based](https://librdf.org/docs/api/objects.html) library
  written in C
- APIs for manipulating the RDF [graph](https://librdf.org/docs/api/model.html)
  and parts - [Statements](https://librdf.org/docs/api/statement.html),
  [Resources and Literals](https://librdf.org/docs/api/node.html)
- Language Bindings in Perl, PHP, Python and Ruby via the [Redland
  Bindings](http://librdf.org/bindings/) package.
- Reading and writing multiple RDF syntaxes with
  [Parsers](https://librdf.org/docs/api/parser.html) and
  [Serializers](https://librdf.org/docs/api/serializer.html) via the [Raptor RDF
  Parser Toolkit](http://librdf.org/raptor/).
- [Storage](https://librdf.org/docs/api/storage.html) for graphs in memory and
  persistently with Sleepycat/Berkeley DB, MySQL 3-5, PostgreSQL, SQLite,
  Openlink Virtuoso, in-memory Trees, files or URIs.
- [Query language](https://librdf.org/docs/api/query.html) support for SPARQL
  1.0 (some 1.1) using [Rasqal](http://librdf.org/rasqal/).
- APIs for accessing the graph by Statement (triples) or by Nodes and Arcs
- Contexts for managing aggregating named graphs and recording provenance.
- [Statement Streams](https://librdf.org/docs/api/stream.html) for efficient
  construction, parsing and serialisation of graphs
- [rdfproc](https://librdf.org/utils/rdfproc.html) RDF processor utility program
- No memory leaks.

## Sources

The packaged sources are available from <http://download.librdf.org/source/>.
The development GIT sources can also be [browsed on
GitHub](http://github.com/dajobe/librdf) or checked out at
git://github.com/dajobe/librdf.git

librdf requires [Raptor](http://librdf.org/raptor/) 2.0.7 or newer and
[Rasqal](http://librdf.org/rasqal/) 0.9.26 or newer to build and run, which can
be downloaded from the same area as the librdf source and binaries.

## License

This library is free software / open source software released under the LGPL 2.1
(GPL) or Apache 2.0 licenses. See
[LICENSE.html](https://librdf.org/LICENSE.html) for full details.

## Installation and Documentation

See [INSTALL.html](https://librdf.org/INSTALL.html) for general installation and
configuration information.

Further documentation is available in the [documents
area](https://librdf.org/docs/README.html) including the [API reference
document](https://librdf.org/docs/api/index.html) and [detailed storage modules
information](https://librdf.org/docs/storage.html).

## Mailing Lists

The [Redland mailing lists](http://librdf.org/lists/) discuss the development
and use of the Redland libraries as well as future plans and announcement of
releases.

--------------------------------------------------------------------------------

Copyright (C) 2000-2024 [Dave Beckett](https://www.dajobe.org/)

Copyright (C) 2000-2005 [University of Bristol](http://www.bristol.ac.uk/)
