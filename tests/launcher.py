#!/usr/bin/env python3
"""Prueba el lanzador nativo con un docker simulado. Uso: tests/launcher.py <ddb-dev> <docker simulado>

Con Wine: RUNNER=wine tests/launcher.py dist/windows-x64/ddb-dev.exe dist/windows-x64/fake-docker.exe
"""
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BIN, FAKE = (Path(a).resolve() for a in sys.argv[1:3])
RUNNER = shlex.split(os.environ.get("RUNNER", ""))
WINDOWS = BIN.suffix == ".exe"
T = Path(tempfile.mkdtemp()).resolve()
LOG = T / "docker.log"
fails = 0

tools = T / "herramientas ñ"
tools.mkdir()
DOCKER = "docker.exe" if WINDOWS else "docker"
shutil.copy(FAKE, tools / DOCKER)
P = T / "Mi app, año"
P.mkdir()
NAME = "Mi-app--a--o"  # un guion por byte, igual que app_id en container/ddb-dev


def native(p):
    """La ruta como la ve ddb-dev: con Wine, el disco Z: es la raiz de Linux."""
    return "Z:" + str(p).replace("/", "\\") if RUNNER else str(p)


def dev(*args, cwd=P, path=None, **env):
    """Ejecuta ddb-dev sin terminal. Devuelve codigo, stdout, stderr y las llamadas a docker."""
    LOG.unlink(missing_ok=True)
    e = {**os.environ, "FAKE_LOG": native(LOG), **env}
    path = native(tools) if path is None else path
    if RUNNER:
        e["WINEPATH"] = path
    else:
        e["PATH"] = path
    r = subprocess.run([*RUNNER, str(BIN), *args], cwd=cwd, env=e, stdin=subprocess.DEVNULL, capture_output=True)
    calls = re.sub(r"\[--name\]\[ddb-dev-[0-9a-f]{16}\]", "", LOG.read_text("utf-8")).splitlines() if LOG.exists() else []
    return r.returncode, r.stdout.decode("utf-8"), r.stderr.decode("utf-8"), calls


def ok(name, condition, detail=""):
    global fails
    print(f"  {'ok   ' if condition else 'FALLA'} {name}")
    if not condition:
        fails += 1
        print("       ", detail)


try:
    print("Sin Docker")
    r = dev("--help", path="")
    ok("--help no necesita docker", r[0] == 0 and "ddb-dev init" in r[1] and not r[3], r)
    script = (ROOT / "container/ddb-dev").read_text("utf-8")
    usage = script[script.index("usage()"):script.index("\nU\n")]
    options = re.findall(r"^  (-+[a-z]+)", usage, re.M)
    ok("--help incluye todas las opciones del contenedor", len(options) > 8 and all(f"  {o} " in r[1] for o in options), options)
    r = dev("--version", path="")
    want = os.environ.get("VERSION")
    ok("--version", r[0] == 0 and (r[1].strip() == f"ddb-dev {want}" if want else r[1].startswith("ddb-dev ")), r)
    r = dev("otra")
    ok("rechaza un comando desconocido", r[0] == 2 and not r[3], r)
    shutil.copy(FAKE, P / DOCKER)
    r = dev("run", path="." if not WINDOWS else "")
    ok("no usa un docker de la carpeta actual", r[0] == 1 and "falta docker" in r[2] and not r[3], r)
    (P / DOCKER).unlink()

    print("init")
    r = dev("init", "--target", "linux-x64", "--image", "otra:1")
    mount = f'[--mount][type=bind,"source={native(P)}",target=/work/{NAME}][-w][/work/{NAME}]'
    ok("monta el proyecto y pasa los argumentos",
       r[3][-1:] == [f"[run][--rm][--init][-i]{mount}[otra:1][ddb-dev][init][--target][linux-x64][--image][otra:1]"], r)
    r = dev("init", "--stdout", FAKE_INSPECT_RC="1")
    ok("baja la imagen si falta, sin ensuciar stdout",
       "[pull][ghcr.io/eastanganelli/ddb:latest]" in r[3] and r[1].split() == "salida de la app".split(), r)
    r = dev("init", FAKE_INSPECT_RC="1", FAKE_PULL_RC="1")
    ok("avisa si la imagen no existe", r[0] == 1 and "no se pudo bajar la imagen" in r[2], r)
    r = dev("init", "--image", "--privileged")
    ok("--image no puede colar una opcion de docker", r[0] == 1 and not r[3], r)

    print("En el contenedor")
    r = dev("debug")
    ok("sin compose.yaml sugiere init", r[0] == 1 and "ddb-dev init" in r[2], r)
    compose = P / "compose.yaml"
    compose.write_text("services: {}\n")
    r = dev("debug", FAKE_BUILD_RC="1")
    ok("si no puede construir, avisa y no ejecuta", r[0] == 1 and "no se pudo construir" in r[2] and "[build]" in r[3][-1], r)
    hard = ["--break", "--", "con espacios", "ñandú 日本", "", 'dijo "hola"', "C:\\fin\\", "a\\\\\"b", "$HOME %PATH% & | ^ *", "--"]
    r = dev("debug", *hard, FAKE_RUN_RC="7")
    ok("los argumentos llegan intactos",
       r[3][-1] == "[compose][-f][compose.yaml][run][--rm][-T][dev][ddb-dev][debug]" + "".join(f"[{a}]" for a in hard), r)
    ok("devuelve el codigo de salida", r[0] == 7, r)
    ok("crea el volumen y construye la imagen la primera vez",
       "[volume][create][ddb-home]" in r[3] and "[compose][-f][compose.yaml][build][dev]" in r[3], r)
    ok("el progreso de docker no va a stdout", r[1].split() == "salida de la app".split(), r)
    os.utime(compose, (2e9, 2e9))
    r = dev("run")
    ok("no la reconstruye si el contenido es el mismo", not any("[build]" in c for c in r[3]), r)
    compose.write_text("services: {a: {}}\n")
    r = dev("run")
    ok("la reconstruye si cambio compose.yaml", any("[build]" in c for c in r[3]), r)
    r = dev("ddb", "pair", "--help")
    ok("ddb", r[3][-1].endswith("[dev][ddb][pair][--help]"), r)
    r = dev("shell")
    ok("shell", r[3][-1].endswith("[dev][bash]"), r)

    print("Errores de Docker")
    r = dev("run", FAKE_DAEMON_RC="1")
    ok("docker sin iniciar", r[0] == 1 and "no responde" in r[2] and "Cannot connect" in r[2], r)
    r = dev("run", FAKE_COMPOSE_RC="1")
    ok("sin Compose", r[0] == 1 and "falta Docker Compose" in r[2], r)
    for version, good in {"2.16.9": False, "1.29.2": False, "v2.17.0": True, "2.24.6-desktop.1": True, "5.0.0": True}.items():
        r = dev("run", FAKE_COMPOSE=version)
        ok(f"Compose {version}", (r[0] == 0) if good else (r[0] == 1 and "es viejo" in r[2]), r)
    if not WINDOWS:
        print("Cortes")
        for sig, group in ((signal.SIGINT, True), (signal.SIGINT, False), (signal.SIGTERM, False)):
            LOG.unlink(missing_ok=True)
            p = subprocess.Popen([str(BIN), "run"], cwd=P, start_new_session=True, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                 env={**os.environ, "FAKE_LOG": str(LOG), "FAKE_SLEEP": "20", "PATH": str(tools)})
            p.stdout.readline()
            (os.killpg if group else os.kill)(p.pid, sig)
            rc, calls = p.wait(10), LOG.read_text("utf-8").splitlines()
            name = re.search(r"\[--name\]\[(.+?)\]", calls[-2] if len(calls) > 1 else "")
            ok(f"{sig.name} {'al grupo' if group else 'solo a ddb-dev'} corta y borra el contenedor",
               rc == 128 + sig and name and calls[-1] == f"[rm][-f][{name[1]}]", (rc, calls))
finally:
    shutil.rmtree(T, ignore_errors=True)

print("Todo bien" if not fails else f"{fails} fallas")
sys.exit(1 if fails else 0)
