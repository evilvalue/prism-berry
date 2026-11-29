"""Publish the current BerryTrip instance.

Run through push.ps1 from the launcher's developer button.

What it does, in order:
  1. rebuilds launcher/instance.zip and launcher/configs.zip from INSTANCE_DIR;
  2. runs `packwiz refresh` so every changed file gets a fresh hash;
  3. uploads new/changed jars from packwiz/mods to the game server over SFTP;
  4. commits and pushes the pack repository (GitHub Pages publishes it).

Secrets live in develope/.env next to this file and are never printed.
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENV_FILE = HERE / ".env"


def load_env() -> dict[str, str]:
    data: dict[str, str] = {}
    if not ENV_FILE.is_file():
        raise SystemExit(f"Нет файла настроек: {ENV_FILE}")
    for raw in ENV_FILE.read_text(encoding="utf-8-sig").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        value = value.strip()
        if len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'":
            value = value[1:-1]
        data[key.strip()] = value
    return data


ENV = load_env()


def setting(name: str, default: str = "") -> str:
    return os.environ.get(name) or ENV.get(name, default)


def run(command: list[str], cwd: Path, check: bool = True) -> int:
    print("+", " ".join(command), flush=True)
    result = subprocess.run(command, cwd=str(cwd))
    if check and result.returncode != 0:
        raise SystemExit(f"Команда завершилась с кодом {result.returncode}: {command[0]}")
    return result.returncode


def packwiz_exe() -> str:
    configured = setting("PACKWIZ_EXE")
    if configured and Path(configured).is_file():
        return configured
    found = shutil.which("packwiz")
    if found:
        return found
    for candidate in (
        Path.home() / "go" / "bin" / "packwiz.exe",
        Path(os.environ.get("LOCALAPPDATA", "")) / "Programs" / "Go" / "bin" / "packwiz.exe",
        Path("C:/Program Files/Go/bin/packwiz.exe"),
    ):
        if candidate.is_file():
            return str(candidate)
    raise SystemExit("packwiz не найден. Укажи PACKWIZ_EXE в develope/.env.")


def add_path(archive: zipfile.ZipFile, source: Path, arcname: str) -> None:
    if source.is_file():
        archive.write(source, arcname)
    elif source.is_dir():
        for item in sorted(source.rglob("*")):
            parts = item.relative_to(source).parts
            if not item.is_file() or any(part.startswith(".") for part in parts):
                continue
            archive.write(item, f"{arcname}/{item.relative_to(source).as_posix()}")


def build_instance_zip(instance: Path, target: Path) -> None:
    mc = instance / "minecraft"
    target.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as archive:
        for name in ("README.txt", "instance.cfg", "mmc-pack.json"):
            if (instance / name).is_file():
                archive.write(instance / name, name)
        for name in ("options.txt", "packwiz-installer-bootstrap.jar", "servers.dat"):
            if (mc / name).is_file():
                archive.write(mc / name, f"minecraft/{name}")
        iris = mc / "config" / "iris.properties"
        if iris.is_file():
            archive.write(iris, "minecraft/config/iris.properties")
        for folder in ("resourcepacks", "shaderpacks"):
            add_path(archive, mc / folder, f"minecraft/{folder}")
    print(f"instance.zip: {target.stat().st_size / 1048576:.1f} МБ", flush=True)


def build_configs_zip(instance: Path, target: Path) -> None:
    mc = instance / "minecraft"
    target.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as archive:
        for folder in ("config", "defaultconfigs"):
            add_path(archive, mc / folder, folder)
        for name in ("options.txt", "servers.dat"):
            if (mc / name).is_file():
                archive.write(mc / name, name)
    print(f"configs.zip: {target.stat().st_size / 1048576:.1f} МБ", flush=True)


def upload_mods(pack_root: Path) -> None:
    if setting("SFTP_SKIP", "").lower() in ("1", "true", "yes"):
        print("SFTP пропущен (SFTP_SKIP).", flush=True)
        return
    try:
        import paramiko
    except ImportError:
        raise SystemExit("Нет paramiko: pip install paramiko")

    host = setting("SFTP_HOST")
    port = int(setting("SFTP_PORT", "22"))
    user = setting("SFTP_USER")
    password = setting("SFTP_PASSWORD")
    if not host or not user or not password:
        raise SystemExit("SFTP_HOST/SFTP_USER/SFTP_PASSWORD не заполнены в develope/.env")

    transport = paramiko.Transport((host, port))
    transport.connect(username=user, password=password)
    sftp = paramiko.SFTPClient.from_transport(transport)
    try:
        mods = pack_root / "mods"
        uploaded = 0
        for jar in sorted(mods.glob("*.jar")):
            remote = f"mods/{jar.name}"
            try:
                if sftp.stat(remote).st_size == jar.stat().st_size:
                    continue
            except OSError:
                pass
            print(f"  -> {remote}", flush=True)
            sftp.put(str(jar), remote)
            uploaded += 1
        print(f"На сервер загружено jar: {uploaded}", flush=True)
    finally:
        sftp.close()
        transport.close()


def publish_repo(pack_root: Path) -> None:
    run(["git", "add", "-A"], pack_root)
    staged = subprocess.run(["git", "diff", "--cached", "--quiet"], cwd=str(pack_root))
    if staged.returncode == 0:
        print("В паке нет изменений — коммит не нужен.", flush=True)
        return
    stamp = time.strftime("%Y-%m-%d %H:%M")
    message = f"pack: publish instance {stamp}"
    run(["git", "-c", "user.name=neopack", "-c", "user.email=neopack@local", "commit", "-m", message], pack_root)
    run(["git", "push", "origin", "main"], pack_root)


def main() -> int:
    pack_root = Path(setting("PACKWIZ_DIR")).expanduser()
    instance = Path(setting("INSTANCE_DIR")).expanduser()
    if not (pack_root / "pack.toml").is_file():
        raise SystemExit(f"PACKWIZ_DIR не похож на пак: {pack_root}")
    if not (instance / "instance.cfg").is_file():
        raise SystemExit(f"INSTANCE_DIR не похож на инстанс: {instance}")

    build_instance_zip(instance, pack_root / "launcher" / "instance.zip")
    build_configs_zip(instance, pack_root / "launcher" / "configs.zip")
    run([packwiz_exe(), "refresh"], pack_root)
    upload_mods(pack_root)
    publish_repo(pack_root)
    print("Готово: пак обновлён, сайт пересоберётся за ~1 минуту.", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
