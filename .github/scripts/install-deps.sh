#!/bin/bash
#
# Build the master branches of Raptor and Rasqal and install them into
# their own prefix for the CI workflows
#
# USAGE: install-deps.sh
#
# Works outside the Redland checkout, because Redland's autogen.sh looks
# for every configure.ac below the current directory.

set -euo pipefail

work=${RUNNER_TEMP:-/tmp}
prefix=$work/deps
export PKG_CONFIG_PATH=$prefix/lib/pkgconfig

rm -rf "$prefix"

for package in raptor rasqal; do
  source_dir=$work/$package-source
  rm -rf "$source_dir"
  git clone --quiet --depth 1 --branch master --recurse-submodules \
    "https://github.com/dajobe/$package.git" "$source_dir"
  echo "$package commit: $(git -C "$source_dir" rev-parse HEAD)"
  (
    cd "$source_dir"
    ./autogen.sh --prefix="$prefix" --disable-gtk-doc
    make -j"$(nproc)"
    make install
  )
done

# Let later steps find them
if test -n "${GITHUB_ENV:-}"; then
  {
    echo "PKG_CONFIG_PATH=$prefix/lib/pkgconfig"
    echo "LD_LIBRARY_PATH=$prefix/lib"
  } >> "$GITHUB_ENV"
fi
