#!/usr/bin/env zsh
# Build in a private copy of public Zsh sources. Never install during a build.
emulate -R zsh
setopt errexit nounset pipefail
typeset project_root=${0:A:h:h}
typeset source_root=${ZSH_BUILD_ROOT:-$project_root/.build/sources/zsh-5.9.2}
source_root=${source_root:A}
typeset build_root=$project_root/.build/zsh
typeset make_command=${MAKE:-make}
[[ -f $source_root/configure && -f $source_root/Src/zsh.h ]] || {
  print -u2 -r -- 'Set ZSH_BUILD_ROOT to an extracted Zsh release. See README.md.'
  exit 1
}
[[ $source_root != $build_root && $source_root != $build_root/* && $build_root != $source_root/* ]] || {
  print -u2 -r -- 'ZSH_BUILD_ROOT must be separate from .build/zsh.'
  exit 1
}
if [[ -f $source_root/config.status ]]; then
  awk '/^sdir[ \t]*=/ { if ($3 == ".") ok = 1 } END { exit !ok }' "$source_root/Src/Modules/Makefile" || {
    print -u2 -r -- 'Configured sources must be an in-tree build using relative source paths.'
    exit 1
  }
fi
mkdir -p "$project_root/.build"
if [[ ! -d $build_root ]]; then
  cp -R -P -p "$source_root" "$build_root"
  print -r -- "$source_root" > "$project_root/.build/source-root"
fi
[[ -f $project_root/.build/source-root && $(<"$project_root/.build/source-root") == $source_root ]] || {
  print -u2 -r -- 'The build cache uses a different source tree. Run make clean first.'
  exit 1
}
cp "$project_root/src/zmdown.c" "$project_root/src/zmdown.mdd" "$project_root/src/render.h" "$build_root/Src/Modules/"
cp "$project_root/src/render.c" "$build_root/Src/Modules/zmd_render.c"
cp "$project_root/vendor/md4c/md4c.c" "$build_root/Src/Modules/zmd_md4c.c"
cp "$project_root/vendor/md4c/entity.c" "$build_root/Src/Modules/zmd_entity.c"
cp "$project_root/vendor/md4c/"{md4c,entity}.h "$build_root/Src/Modules/"
if [[ ! -f $build_root/config.status ]]; then
  (cd "$build_root"; ./configure --enable-dynamic)
elif ! awk '$1 == "name=zmdown" { found = 1 } END { exit !found }' "$build_root/config.modules"; then
  (cd "$build_root"; ./config.status --recheck; ./config.status)
fi
"$make_command" -C "$build_root/Src"
typeset module_extension
module_extension=$(awk '$1 == "DL_EXT" && $2 == "=" { print $3; exit }' "$build_root/Src/Makefile")
[[ -n $module_extension && -f $build_root/Src/Modules/zmdown.$module_extension ]]
mkdir -p "$project_root/.build/modules"
cp "$build_root/Src/Modules/zmdown.$module_extension" "$project_root/.build/modules/"
"$build_root/Src/zsh" -dfc 'module_path=("$1"); zmodload zmdown; zmdown --version' zmdown-build "$project_root/.build/modules"
