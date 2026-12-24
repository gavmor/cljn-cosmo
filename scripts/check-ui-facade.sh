#!/bin/sh
# Kit-owned UI facade gate (kit.ui-facade): form/consequence
# mismatch must stay unrepresentable in every app.
#
# Usage (from app root):
#   check-ui-facade.sh [src-dir]
# Renderer allowlist: .ui-facade-allow, one path per line
# (relative to app root) -- the only files allowed raw tab
# widgets. Pane files: .ui-facade-panes, one path per line --
# no raw ui.* widgets beyond text/layout primitives there.
# Allowlist shrinks monotonically; growing it needs an RFC
# amendment in the app, not a quiet edit here.
set -eu
src=${1:-src}
fail=0
allow=""
[ -f .ui-facade-allow ] && allow=$(cat .ui-facade-allow)
filter_allow() {
  # stdin hits path:line:text; drop allowlisted paths
  while IFS= read -r line; do
    p=${line%%:*}; skip=0
    for a in $allow; do [ "$p" = "$a" ] && skip=1; done
    [ "$skip" -eq 0 ] && printf '%s\n' "$line"
  done
}
# TabItemButton is banned everywhere, renderer included:
# tabs navigate, actions act; a trailing utility in the tab
# bar is the original violation.
hits=$(grep -RInE 'tab_item_button|TabItemButton' "$src" \
  --include='*.jank' || true)
if [ -n "$hits" ]; then
  echo "UI facade gate: TabItemButton banned (tabs never act):"
  echo "$hits"; fail=1
fi
# Raw tab widgets only in the allowlisted rendering layer.
hits=$(grep -RInE 'begin-tab-item|begin_tab_item|with-tab-item|with-tab-bar|begin-tab-bar|begin_tab_bar' \
  "$src" --include='*.jank' | filter_allow || true)
if [ -n "$hits" ]; then
  echo "UI facade gate: raw tab widget outside renderer allowlist:"
  echo "$hits"; fail=1
fi
# Raw descriptor literals anywhere in app src: descriptors
# are built only by kit.ui-facade smart constructors.
hits=$(grep -RInE ':kind :(mode|action|toggle|selection|text-input|bounded-numeric|disclosure|display)\b' \
  "$src" --include='*.jank' || true)
if [ -n "$hits" ]; then
  echo "UI facade gate: raw descriptor literal (use kit.ui-facade constructors):"
  echo "$hits"; fail=1
fi
# Pane files render projected slices; no raw widgets there.
if [ -f .ui-facade-panes ]; then
  for pane in $(cat .ui-facade-panes); do
    [ -f "$pane" ] || continue
    hits=$(grep -nE '\bui\.[a-z_]+' "$pane" \
      | grep -v 'ui\.theme' | grep -v 'ui\.text' \
      | grep -v 'ui\.separator' | grep -v 'ui\.progress' \
      | grep -vE 'ui\.(push|pop|begin_child|end_child|channels)' \
      || true)
    if [ -n "$hits" ]; then
      echo "UI facade gate: raw ui.* widget in pane $pane:"
      echo "$hits"; fail=1
    fi
  done
fi
[ "$fail" -eq 0 ] && echo "UI facade gate: ok"
exit "$fail"
