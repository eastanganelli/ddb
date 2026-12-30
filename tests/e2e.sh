#!/usr/bin/env bash
# Prueba de punta a punta en Linux. Uso: tests/e2e.sh <carpeta-con-binarios>
set -u
BIN=$(cd "$1" && pwd); T=$(mktemp -d); PORT=47811; FAILS=0
export HOME=$T/home; mkdir -p "$HOME"
agent() { DDB_HOME=$T/agent "$BIN/ddbd" "$@"; }
cli()   { DDB_HOME=$T/cli "$BIN/ddb" "$@"; }
ok()    { if eval "$2"; then echo "  ok    $1"; else echo "  FALLA $1"; FAILS=$((FAILS+1)); fi; }
has()   { grep -qF -- "$1" "$T/out"; }
trap 'kill $AGENT 2>/dev/null; sleep .3; rm -rf "$T"' EXIT

DDB_HOME=$T/agent "$BIN/ddbd" --port $PORT --allow-admin --allow-public >"$T/agent.log" 2>&1 & AGENT=$!
sleep 1

pair_start() { DDB_HOME=$T/agent "$BIN/ddbd" pair --no-mdns >"$T/pair.log" 2>&1 & PAIR=$!; sleep 1.2
  CODE=$(grep -oE '^ +[0-9]{6}$' "$T/pair.log" | tr -d ' '); PPORT=$(grep -oE ':[0-9]+$' "$T/pair.log" | head -1 | tr -d :); }

echo "Emparejamiento"
pair_start; BAD=$(printf %06d $(( (10#$CODE + 1) % 1000000 )))
for i in 1 2 3; do cli pair 127.0.0.1:$PPORT $BAD >"$T/out" 2>&1; done
ok "codigo incorrecto rechazado" 'has "codigo incorrecto"'
sleep .5; ok "se cierra tras 3 intentos" '! kill -0 $PAIR 2>/dev/null'
cli pair 127.0.0.1:$PPORT $CODE >"$T/out" 2>&1; ok "el codigo viejo ya no sirve" '[ $? -ne 0 ]'
pair_start; cli pair 127.0.0.1:$PPORT $CODE >"$T/out" 2>&1; ok "codigo correcto" 'has "Emparejado con"'
ok "claves privadas con permiso 600" '[ "$(stat -c %a $T/cli/client.pem $T/agent/agent.pem | sort -u)" = 600 ]'

for i in 1 2 3 4 5 6; do DDB_HOME=$T/race "$BIN/ddb" pair 127.0.0.1:1 000000 >/dev/null 2>&1 & done; wait %2 %3 %4 %5 %6 %7 2>/dev/null; sleep .5
ok "identidad unica con arranques simultaneos" '[ "$(ls $T/race | tr "\n" " ")" = "client.pem " ]'

echo "Descubrimiento"
cli devices >"$T/out" 2>&1; ok "devices: listo" 'has listo'
sed -i "s/\t$PORT\t/\t1\t/" "$T/cli/devices"; cli apps >"$T/out" 2>&1
ok "encuentra al equipo por mDNS si cambio la direccion" 'has "No hay apps" && grep -q "	$PORT	" $T/cli/devices'

echo "Instalar y ejecutar"
A=$T/app; mkdir -p "$A/lib dir"
cat >"$A/main" <<'S'
#!/bin/sh
echo "hola ñ args=$# 1=$1"; echo "por stderr" >&2; echo dato > creado-por-la-app
[ "$1" = largo ] && { sleep 300 & wait; }
exit 7
S
echo uno >"$A/lib dir/ñandú.txt"; echo viejo >"$A/viejo.txt"; head -c 5000000 /dev/urandom >"$A/grande.bin"
cli install "$A" --id demo >"$T/out" 2>&1; ok "instala todo" 'has "4 de 4"'
F=$T/agent/apps/demo/files; ok "contenido identico" 'diff -r $A $F'
cli install "$A" --id demo >"$T/out" 2>&1; ok "sin cambios no envia nada" 'has "0 de 4"'
cli run "$A" --id demo -- "con espacio" >"$T/out" 2>&1; RC=$?
ok "run devuelve el codigo de la app" '[ $RC -eq 7 ]'
ok "stdout, stderr y argumentos" 'has "hola ñ args=1 1=con espacio" && has "por stderr"'
echo dos >"$A/lib dir/ñandú.txt"; rm "$A/viejo.txt"
cli install "$A" --id demo >"$T/out" 2>&1; ok "incremental: 1 enviado, 1 borrado" 'has "1 de 3" && has "1 borrados"'
ok "no toca lo que creo la app" '[ -f $F/creado-por-la-app ] && [ ! -e $F/viejo.txt ]'
echo extra >"$T/extra.cfg"; cli push "$T/extra.cfg" demo/conf >"$T/out" 2>&1; ok "push a subcarpeta" '[ -f $F/conf/extra.cfg ]'

echo "Ciclo de vida"
cli start demo -- largo >"$T/out" 2>&1; sleep .4; cli apps >"$T/out" 2>&1; ok "figura corriendo" 'has "corriendo (pid"'
ok "tiene un proceso hijo" 'pgrep -f "sleep 300" >/dev/null'
( DDB_HOME=$T/cli timeout 3 "$BIN/ddb" logs demo -f >"$T/follow" 2>&1 ) & sleep 1; cli stop demo >"$T/out" 2>&1; wait $! 2>/dev/null
ok "stop detiene" 'has Detenida'; ok "logs -f termina al detener" 'grep -q "termino con codigo" $T/follow'
ok "stop mata a los hijos" '! pgrep -f "sleep 300" >/dev/null'
cli start demo --exe grande.bin >"$T/out" 2>&1; ok "binario invalido: error claro" 'has "no se pudo ejecutar"'
cli push "$T/extra.cfg" nohay >"$T/out" 2>&1; ok "app inexistente" 'has "no esta instalada"'

echo "Tuneles y stdio"
cat >"$A/eco.py" <<'S'
#!/usr/bin/env python3
import socket,sys,os
if len(sys.argv)>1:
    s=socket.create_server(("127.0.0.1",int(sys.argv[1]))); print("var="+os.environ.get("MI_VAR","")); sys.stdout.flush()
    while True:
        c,_=s.accept()
        while d:=c.recv(65536): c.sendall(d)
        c.close()
while d:=os.read(0,65536): os.write(1,d)
sys.exit(5)
S
chmod +x "$A/eco.py"
DDB_HOME=$T/cli "$BIN/ddb" run "$A" --id demo --exe eco.py --env "MI_VAR=a b" --forward 47821:47822 -- 47822 >"$T/run" 2>&1 & RUN=$!
python3 - >"$T/out" 2>&1 <<'S'
import socket,threading,os,time
data=os.urandom(20_000_000)
for _ in range(50):
    try: c=socket.create_connection(("127.0.0.1",47821)); break
    except OSError: time.sleep(.1)
threading.Thread(target=lambda:(c.sendall(data),c.shutdown(1))).start()
got=b"".join(iter(lambda:c.recv(1<<16),b""))
print("igual" if got==data else f"distinto {len(got)}")
S
ok "tunel: 20 MB ida y vuelta a la vez" 'has igual'
cli stop demo >/dev/null 2>&1; wait $RUN; ok "variables de entorno" 'grep -q "var=a b" $T/run'
head -c 9000000 /dev/urandom >"$T/in"
cli exec demo -- eco.py <"$T/in" >"$T/exec.out" 2>"$T/out"; RC=$?
ok "exec: stdin/stdout binarios y codigo de salida" 'cmp "$T/in" "$T/exec.out" && [ $RC -eq 5 ]'
DDB_HOME=$T/cli timeout 2 "$BIN/ddb" exec demo -- main largo </dev/null >/dev/null 2>&1; sleep 1
ok "si la CLI se corta, el proceso remoto muere" '! pgrep -f "sleep 300" >/dev/null'
ok "path" 'cli path demo | grep -q "/apps/demo/files$"'

echo "Seguridad"
FP=$(cut -f1 "$T/cli/devices")
if [ -x "$BIN/ddb-hostile" ]; then DDB_HOME=$T/cli "$BIN/ddb-hostile" 127.0.0.1 $PORT $FP || FAILS=$((FAILS+1)); fi
ok "nada escrito fuera de files" '[ ! -e /tmp/evil ] && [ -z "$(find $T/agent -name x)" ]'
mkdir -p "$T/otro"; cp "$T/cli/devices" "$T/otro/"; DDB_HOME=$T/otro "$BIN/ddb" apps >"$T/out" 2>&1
ok "cliente no emparejado rechazado" 'has "rechazo la conexion"'
agent peers >"$T/out"; NAME=$(cut -d' ' -f1 "$T/out"); agent revoke "$NAME" >/dev/null; cli apps >"$T/out" 2>&1
ok "revoke tiene efecto inmediato" 'has "rechazo la conexion"'
if [ "$(id -u)" = 0 ]; then agent --port 47812 >"$T/out" 2>&1; ok "se niega a correr como root" 'has "root"'; fi

ok "sin errores de memoria" '! grep -qE "AddressSanitizer|runtime error" $T/agent.log'
echo; [ $FAILS = 0 ] && echo "TODO OK" || { echo "$FAILS FALLAS"; tail -20 "$T/agent.log"; exit 1; }
