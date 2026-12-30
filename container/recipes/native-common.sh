# Compartido por cpp y rust: debug con GDB. shellcheck shell=bash
native_debug() {
  local gdb=gdb
  case $TARGET in
    windows-x64)
      gdb=x86_64-w64-mingw32-gdb
      install -m 755 /usr/share/win64/gdbserver.exe -D "$OUT/.ddb/gdbserver.exe"
      START_EXE=.ddb/gdbserver.exe
      RUN_ARGS=(--once 127.0.0.1:2346 "$EXE")
      FORWARDS=(2345:2346) ;;
    linux-x64)
      # Por stdio: gdbserver escucharia en todas las interfaces aunque se le pida 127.0.0.1.
      install -m 755 /usr/bin/gdbserver -D "$OUT/.ddb/gdbserver"
      LISTEN=2345
      EXEC=(.ddb/gdbserver - "./$EXE" "${APP_ARGS[@]}") ;;
    *) unsupported debug ;;
  esac
  ATTACH_HINT="$gdb $OUT/$EXE -ex 'target remote 127.0.0.1:2345'"
  LAUNCH=$(jq -n --arg p "$OUT/$EXE" --arg g "$(command -v $gdb)" --arg cwd "$SRC" \
    '{name:"ddb: adjuntar (GDB)",type:"cppdbg",request:"launch",MIMode:"gdb",program:$p,cwd:$cwd,miDebuggerPath:$g,miDebuggerServerAddress:"127.0.0.1:2345",stopAtEntry:true}')
}
# Elige el unico ejecutable de $OUT, salvo que se haya indicado --exe.
pick_exe() {
  if [[ -z $EXE ]]; then
    local found=()
    while IFS= read -r f; do
      if [[ $OS == windows ]]; then [[ $f == *.exe ]] && found+=("$f")
      elif [[ -x $OUT/$f && $f != *.so* && $f != *.dylib ]]; then found+=("$f"); fi
    done < <(find "$OUT" -maxdepth 1 -type f -printf '%f\n' | sort)
    ((${#found[@]} == 1)) || die "la compilacion genero ${#found[@]} ejecutables (${found[*]:-ninguno}): indica --exe"
    EXE=${found[0]}
  fi
  [[ -f $OUT/$EXE ]] || die "no existe $EXE en $OUT"
}
