#!/usr/bin/env python3
#
# Convert Markdown to XHTML that the Redland website building scripts
# can deal with
#
# USAGE:
#   python3 markdown-to-html.py INPUT-MD OUTPUT-HTML
#
# The program named by the PANDOC environment variable is used, or pandoc
# if it is not set.  OUTPUT-HTML is written only if the conversion worked.
#
# Copyright (C) 2026, David Beckett http://www.dajobe.org/
#
# This package is Free Software and part of Redland http://librdf.org/
#
# It is licensed under the following three licenses as alternatives:
#   1. GNU Lesser General Public License (LGPL) V2.1 or any newer version
#   2. GNU General Public License (GPL) V2 or any newer version
#   3. Apache License, V2.0 or any newer version
#
# You may not use this file except in compliance with at least one of
# the above three licenses.
#
# See LICENSE.html or LICENSE.txt at the top of this package for the
# complete terms and further detail along with the license texts for
# the licenses in COPYING.LIB, COPYING and LICENSE-2.0.txt respectively.

import os
import re
import subprocess
import sys

HEADER = """<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.0 Strict//EN" "http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd">
<html xmlns="http://www.w3.org/1999/xhtml" lang="en" xml:lang="en">
<head>
  <title>Redland RDF Application Framework - {title}</title>
  <style type="text/css">
<!--
pre
{{
	margin: 1em 4em 1em 4em;
	background-color: #eee;
	padding: 0.5em;
	border-color: #006;
	border-width: 1px;
	border-style: dotted;
}}
-->
  </style>
</head>
<body>
"""

FOOTER = """
<hr />

<p>Copyright (C) 2010 <a href="http://www.dajobe.org/">Dave Beckett</a></p>

</body>
</html>
"""


def main():
    """
    Main function to convert a Markdown file to an XHTML file.
    """
    progname = os.path.basename(sys.argv[0])

    if len(sys.argv) != 3:
        print(f"USAGE: {progname} INPUT-MD OUTPUT-HTML", file=sys.stderr)
        sys.exit(1)

    input_file, output_file = sys.argv[1:]
    pandoc = os.environ.get("PANDOC") or "pandoc"

    try:
        body = subprocess.run(
            [
                pandoc,
                "--from=markdown_strict",
                "--to=html",
                "--wrap=preserve",
                input_file,
            ],
            check=True,
            stdout=subprocess.PIPE,
            encoding="utf-8",
        ).stdout
    except (OSError, subprocess.CalledProcessError) as e:
        print(f"{progname}: Cannot convert {input_file} - {e}", file=sys.stderr)
        sys.exit(1)

    # Use the first H1 as the title
    match = re.search(r"<h1[^>]*>([^<]+)</h1>", body)
    if not match:
        print(
            f"{progname}: no <h1> found in the HTML for {input_file}",
            file=sys.stderr,
        )
        sys.exit(1)

    try:
        with open(output_file, "w", encoding="utf-8") as out_f:
            out_f.write(HEADER.format(title=match.group(1)))
            out_f.write(body)
            out_f.write(FOOTER)
    except OSError as e:
        print(f"{progname}: Cannot create {output_file} - {e}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
