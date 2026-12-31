# .NET. Publica autocontenido: el equipo no necesita tener .NET instalado. shellcheck shell=bash
recipe_build() {
  need dotnet
  local rid config=Release files win=()
  case $TARGET in windows-x64) rid=win-x64 ;; macos-*) rid=osx-$ARCH ;; *) rid=$TARGET ;; esac
  [[ $MODE == debug ]] && config=Debug
  [[ $OS != windows ]] || win=(-p:EnableWindowsTargeting=true)   # WPF y WinForms desde Linux
  if [[ -z $PROJECT ]]; then
    mapfile -t files < <(find "$SRC" -maxdepth 3 -name '*.csproj' -not -path '*/.ddb/*' | sort)
    ((${#files[@]} == 1)) || die "encontre ${#files[@]} proyectos: indica --project <ruta al .csproj>"
    PROJECT=${files[0]}
  else PROJECT=$(cd "$SRC" && realpath "$PROJECT"); fi
  # artifacts aparte: no pisa los bin/obj de Visual Studio si la carpeta esta compartida con Windows.
  dotnet publish "$PROJECT" -c $config -r "$rid" --self-contained -o "$OUT" --artifacts-path "$WORK/dotnet" \
    "${win[@]}" -p:DebugType=portable -p:PublishSingleFile=false -v minimal -nologo
  if [[ -z $EXE ]]; then
    EXE=$(dotnet msbuild "$PROJECT" -getProperty:AssemblyName)
    [[ $OS != windows ]] || EXE+=.exe
  fi
  [[ -f $OUT/$EXE ]] || die "no existe $EXE: ¿el proyecto genera un ejecutable? (indica --exe)"
}
recipe_debug() {
  local dir=$DDB_SHARE/netcoredbg/$TARGET bin=netcoredbg
  [[ -d $dir ]] || unsupported debug
  [[ $OS != windows ]] || bin=netcoredbg.exe
  cp -r "$dir/." "$OUT/.ddb/"
  LISTEN=4711
  EXEC=(".ddb/$bin" --interpreter=vscode)
}
recipe_launch() {
  local dir; dir=$(remote_dir)
  jq -n --arg p "$dir/$EXE" --arg cwd "$dir" '{name:"ddb: .NET",type:"coreclr",request:"launch",debugServer:4711,program:$p,cwd:$cwd,args:$ARGS.positional,console:"internalConsole",justMyCode:true}' --args "${APP_ARGS[@]}"
}
# En Windows, Debug.WriteLine llega por OutputDebugString y lo captura el agente. En el resto hay que pedirlo.
recipe_logs() { [[ $OS == windows ]] || ENVS=(DOTNET_DebugWriteToStdErr=1); }
