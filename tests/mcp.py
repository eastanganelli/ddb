#!/usr/bin/env python3
"""Prueba "ddb-dev mcp" con un docker simulado. Uso: tests/mcp.py <ddb-dev> <docker simulado>

Con Wine: RUNNER=wine tests/mcp.py dist/windows-x64/ddb-dev.exe dist/windows-x64/fake-docker.exe
"""
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

BIN, FAKE = (Path(a).resolve() for a in sys.argv[1:3])
RUNNER = shlex.split(os.environ.get("RUNNER", ""))
WINDOWS = BIN.suffix == ".exe"
T = Path(tempfile.mkdtemp()).resolve()
LOG = T / "docker.log"
P = T / "Mi app ñ"
META = {"io.modelcontextprotocol/protocolVersion": "2026-07-28", "io.modelcontextprotocol/clientCapabilities": {}}
SECRET, TOKEN = "valor-del-env-123", "ghp_" + "a1B2" * 9
fails = 0


def native(p):
    return "Z:" + str(p).replace("/", "\\") if RUNNER else str(p)


def ok(name, condition, detail=""):
    global fails
    print(f"  {'ok   ' if condition else 'FALLA'} {name}")
    if not condition:
        fails += 1
        print("       ", detail)


class Client:
    def __init__(self, folder=P, **env):
        e = {**os.environ, "FAKE_LOG": native(LOG), **env}
        e["WINEPATH" if RUNNER else "PATH"] = native(T / "bin")
        e.pop("CLAUDE_PROJECT_DIR", None)
        LOG.unlink(missing_ok=True)
        self.p = subprocess.Popen([*RUNNER, str(BIN), "mcp", native(folder)], env=e, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL)

    def send(self, method, params=None, id=1, meta=META):
        m = {"jsonrpc": "2.0", "method": method, "params": {**(params or {}), **({"_meta": meta} if meta else {})}}
        if id is not None:
            m["id"] = id
        self.raw(json.dumps(m))

    def raw(self, text):
        self.p.stdin.write(text.encode() + b"\n")
        self.p.stdin.flush()

    def read(self):
        return json.loads(self.p.stdout.readline())

    def ask(self, *a, **k):
        self.send(*a, **k)
        return self.read()

    def tool(self, name, **args):
        r = self.ask("tools/call", {"name": name, "arguments": args})["result"]
        return r["isError"], r["content"][0]["text"]

    def close(self):
        """Cierra stdin. Devuelve el codigo de salida y lo que quedaba en stdout."""
        rest = self.p.communicate(timeout=20)[0]
        return self.p.returncode, rest


try:
    (T / "bin").mkdir()
    shutil.copy(FAKE, T / "bin" / ("docker.exe" if WINDOWS else "docker"))
    (P / "src").mkdir(parents=True)
    (P / "CMakeLists.txt").write_text(f"project(demo)\n# {SECRET} {TOKEN}\n", "utf-8")
    (P / "src" / "ventana ñ.cpp").write_text("int main() {}\n")
    (P / ".env").write_text(f'CLAVE="{SECRET}"\n')
    (P / "server.pem").write_text("x")
    (T / "afuera").mkdir()
    (T / "afuera" / "ajeno.csproj").write_text("AJENO")

    print("Protocolo")
    c = Client()
    r = c.ask("server/discover")["result"]
    ok("server/discover", r["resultType"] == "complete" and r["supportedVersions"] == ["2026-07-28"] and r["capabilities"] == {"tools": {}}
       and r["ttlMs"] > 0 and r["_meta"]["io.modelcontextprotocol/serverInfo"]["name"] == "ddb-dev", r)
    r = c.ask("tools/list", id="a")
    ok("tools/list", r["id"] == "a" and [t["name"] for t in r["result"]["tools"]] == ["inspect", "build"]
       and all(t["inputSchema"]["type"] == "object" for t in r["result"]["tools"]), r)
    codes = [c.ask("tools/list", meta={**META, "io.modelcontextprotocol/protocolVersion": "1900-01-01"})["error"],
             c.ask("tools/list", meta=None)["error"], c.ask("otro")["error"], c.ask("tools/call", {"name": "run"})["error"]]
    c.raw("{no es json")
    codes.append(c.read()["error"])
    ok("errores", [e["code"] for e in codes] == [-32022, -32602, -32601, -32602, -32700] and codes[0]["data"]["supported"] == ["2026-07-28"], codes)
    ok("termina al cerrar stdin, sin nada mas en stdout", c.close() == (0, b""))
    c = Client()
    r = c.ask("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "x", "version": "1"}}, meta=None)["result"]
    c.send("notifications/initialized", id=None, meta=None)
    ok("cliente anterior, con initialize", r["protocolVersion"] == "2025-06-18" and len(c.ask("tools/list", meta=None)["result"]["tools"]) == 2, r)

    print("inspect")
    if WINDOWS and not RUNNER:
        import _winapi
        _winapi.CreateJunction(str(T / "afuera"), str(P / "enlace"))  # a diferencia de un enlace simbolico, no pide permisos
    elif not RUNNER:  # Wine muestra los enlaces de Linux como archivos comunes
        (P / "enlace").symlink_to(T / "afuera", target_is_directory=True)
        (P / "enlace.csproj").symlink_to(T / "afuera" / "ajeno.csproj")
    err, text = c.tool("inspect")
    ok("muestra archivos y como se compila", not err and "src/ventana ñ.cpp" in text and "project(demo)" in text and "ddb-dev init" in text, text)
    ok("oculta .env, claves y lo que apunta afuera", not any(s in text for s in (SECRET, TOKEN, ".env", "server.pem", "enlace", "AJENO")), text)
    err, text = c.tool("build")
    ok("build sin compose.yaml", err and "ddb-dev init" in text and not LOG.exists(), text)
    c.close()

    print("build")
    (P / "compose.yaml").write_text("# Generado por ddb-dev init: cpp para windows-x64. Se puede editar.\nservices: {}\n")
    c = Client(FAKE_RUN_RC="1", FAKE_OUTPUT=f"\x1b[31mmain.cpp:1: error\x1b[0m {SECRET}")
    err, text = c.tool("build", exe="demo.exe")
    calls = LOG.read_text("utf-8")
    run = calls.splitlines()[-1]
    ok("devuelve los errores del compilador, sin colores ni secretos", err and "main.cpp:1: error [oculto]" in text, text)
    ok("compila en docker run, sin ddb-home", run.startswith("[run][--rm]") and "ddb-home" not in calls
       and run.endswith("[mi-app-dev][ddb-dev][build][--target][windows-x64][--exe][demo.exe]") and native(P) in run, calls)
    before = len(LOG.read_text("utf-8"))
    bad = [c.tool("build", project="../otro"), c.tool("build", target="ps5"), c.tool("build", exe="--image"), c.tool("build", otra="x")]
    ok("rechaza argumentos fuera del proyecto o desconocidos", all(e for e, _ in bad) and len(LOG.read_text("utf-8")) == before, bad)
    c.close()

    print("Cancelar")
    for how in ("cancelled", "stdin"):
        c = Client(FAKE_SLEEP="15")
        c.send("tools/call", {"name": "build", "arguments": {}}, id=7)
        for _ in range(100):
            if LOG.exists() and "[ddb-dev][build]" in LOG.read_text("utf-8"):
                break
            time.sleep(0.1)
        start = time.time()
        if how == "cancelled":
            c.send("notifications/cancelled", {"requestId": 7}, id=None)
            alive = c.ask("tools/list", id=8)["id"] == 8
        rc, rest = c.close()
        name = re.search(r"\[--name\]\[(.+?)\]", LOG.read_text("utf-8"))[1]
        ok(f"{how}: corta, borra el contenedor y no responde", rc == 0 and rest == b"" and time.time() - start < 10
           and f"[rm][-f][{name}]" in LOG.read_text("utf-8"), (rc, rest, time.time() - start))
finally:
    shutil.rmtree(T, ignore_errors=True)

print("Todo bien" if not fails else f"{fails} fallas")
sys.exit(1 if fails else 0)
