$NetBSD$

The sqlite tests need -lpthread on the BSDs, and must not download
the amalgamation in a package build. Upstream after 1.2.6.

--- test/test-link.sh.orig
+++ test/test-link.sh
@@ -50,6 +50,13 @@ case "$(uname -s)" in
     *)                      NEED_LDL="-ldl" ;;
 esac
 
+# sqlite3.c creates threads: pthread_create is in libthr on FreeBSD and
+# in libpthread on the other BSDs and on glibc before 2.34.
+case "$SOEXT" in
+    dll) NEED_LPTHREAD="" ;;
+    *)   NEED_LPTHREAD="-lpthread" ;;
+esac
+
 TMP="$(mktemp -d)"
 trap 'rm -rf "$TMP"' EXIT INT TERM
 PASS=0
@@ -84,6 +91,8 @@ winprog() {
 SQLITE_URL="https://sqlite.org/2026/sqlite-amalgamation-3530200.zip"
 download_sqlite() {
     [ -f "$ROOT/bench/sqlite3.c" ] && return 0
+    # package builds have no network
+    [ -n "$NO_NETWORK" ] && return 1
     if command -v curl >/dev/null 2>&1; then
         curl -sSL "$SQLITE_URL" -o "$TMP/sqlite.zip" || return 1
     elif command -v wget >/dev/null 2>&1; then
@@ -175,7 +184,7 @@ EOF
     if "$RCC" -shared -fPIC -I"$ROOT/bench" "$ROOT/bench/sqlite3.c" \
             -o "$TMP/libsqlite3.$SOEXT" 2>"$TMP/e3" \
         && "$RCC" -I"$ROOT/bench" "$TMP/sqdrv.c" "$TMP/libsqlite3.$SOEXT" \
-            -o "$TMP/sqsh" 2>>"$TMP/e3" \
+            $NEED_LPTHREAD -o "$TMP/sqsh" 2>>"$TMP/e3" \
         && [ "$(runlib "$TMP/sqsh" 2>>"$TMP/e3" | sed -n 's/.*\(x=[0-9]*\)/\1/p')" = "x=42" ]; then
         pass "sqlite3 shared library (.$SOEXT)"
     else
@@ -186,7 +195,7 @@ EOF
     if "$RCC" -c -I"$ROOT/bench" "$ROOT/bench/sqlite3.c" -o "$TMP/sqlite3.o" 2>"$TMP/e4" \
         && "$AR" rcs "$TMP/libsqlite3.a" "$TMP/sqlite3.o" 2>>"$TMP/e4" \
         && "$RCC" -I"$ROOT/bench" "$TMP/sqdrv.c" "$TMP/libsqlite3.a" \
-            -o "$TMP/sqar" 2>>"$TMP/e4" \
+            $NEED_LPTHREAD -o "$TMP/sqar" 2>>"$TMP/e4" \
         && [ "$("$(winprog "$TMP/sqar")" 2>>"$TMP/e4" | sed -n 's/.*\(x=[0-9]*\)/\1/p')" = "x=42" ]; then
         pass "sqlite3 static archive (.a)"
     else
