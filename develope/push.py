"""Publish the current BerryTrip instance.

Run through push.ps1 from the launcher's publish editor.

Without --selection it keeps the old behaviour: every client file is packed and
the pack's mods are left untouched. With --selection it applies exactly the
JSON written by the editor:

    {
      "files": ["config/foo.toml", "resourcepacks/x.zip", ...],
      "mods": {"keep": ["mods/foo.pw.toml", ...], "add": ["mods/local.jar"]}
    }

A mod missing from "keep" is removed from the pack, so PackSync deletes it for
players too. Files listed in "add" are copied from the instance into the pack.
Selected configs, resourcepacks, shaderpacks, emotes and client files are also
copied into the pack: instance.zip/configs.zip only cover fresh installs, while
existing players get updates through the pack index.

Before anything is written the instance is snapshotted into develope/backups/:
mods, configs, packs, emotes and the instance files. Unchanged files are
shared with the previous snapshot by hard link, so a backup costs seconds and
only the size of what changed. --list-backups shows the snapshots; --backup (push.ps1 -Backup) takes one on
demand and --restore NAME (push.ps1 -Restore NAME) rolls the instance back
after snapshotting the state it replaces. The publish editor's backup dialog
drives the same commands.

Secrets live in develope/.env next to this file and are never printed.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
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


def hidden(rel: Path) -> bool:
    return any(part.startswith(".") for part in rel.parts)


SECRET_SUFFIXES = (".p12", ".pfx", ".keystore", ".jks")
SECRET_WORDS = ("token", "link", "secret", "password")


def is_secret(rel: str | Path) -> bool:
    """The author's credentials, never pack content.

    The publish editor already hides these, but push.py is also the last gate
    before files reach a public repository: a stale selection file or the
    no-selection fallback must not upload the Telegram token or a keystore.
    """
    text = str(rel).replace("\\", "/").lower()
    if text.endswith(SECRET_SUFFIXES):
        return True
    if "berryauth" not in text and "berrytrip" not in text:
        return False
    return any(word in text for word in SECRET_WORDS)


def add_file(archive: zipfile.ZipFile, source: Path, arcname: str) -> None:
    if source.is_file():
        archive.write(source, arcname)


def add_tree(archive: zipfile.ZipFile, source: Path, arcname: str) -> None:
    if not source.is_dir():
        return
    for item in sorted(source.rglob("*")):
        rel = item.relative_to(source)
        if item.is_file() and not hidden(rel) and not is_secret(rel):
            archive.write(item, f"{arcname}/{rel.as_posix()}")


def build_instance_zip(instance: Path, source: Path, target: Path, selected: set[str] | None = None) -> None:
    # instance.cfg/mmc-pack.json describe the install; everything players
    # receive comes from `source` (the publish folder), never from the game the
    # author plays in.
    mc = source
    target.parent.mkdir(parents=True, exist_ok=True)

    def wanted(rel: str) -> bool:
        return selected is None or rel in selected

    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as archive:
        for name in ("README.txt", "instance.cfg", "mmc-pack.json"):
            if (instance / name).is_file():
                archive.write(instance / name, name)
        for name in ("options.txt", "packwiz-installer-bootstrap.jar", "servers.dat"):
            if wanted(name):
                add_file(archive, mc / name, f"minecraft/{name}")
        if wanted("config/iris.properties"):
            add_file(archive, mc / "config" / "iris.properties", "minecraft/config/iris.properties")
        for folder in ("resourcepacks", "shaderpacks"):
            if selected is None:
                add_tree(archive, mc / folder, f"minecraft/{folder}")
            else:
                for rel in sorted(selected):
                    if rel.startswith(f"{folder}/"):
                        add_file(archive, mc / rel, f"minecraft/{rel}")
    print(f"instance.zip: {target.stat().st_size / 1048576:.1f} МБ", flush=True)


def build_configs_zip(source: Path, target: Path, selected: set[str] | None = None) -> None:
    mc = source
    target.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as archive:
        if selected is None:
            for folder in ("config", "defaultconfigs"):
                add_tree(archive, mc / folder, folder)
            for name in ("options.txt", "servers.dat"):
                add_file(archive, mc / name, name)
        else:
            for rel in sorted(selected):
                if is_secret(rel):
                    continue
                if rel.startswith(("config/", "defaultconfigs/", "options.txt", "servers.dat")):
                    add_file(archive, mc / rel, rel)
    print(f"configs.zip: {target.stat().st_size / 1048576:.1f} МБ", flush=True)


def read_selection(path: Path) -> tuple[set[str], set[str], set[str], Path | None, bool]:
    data = json.loads(path.read_text(encoding="utf-8-sig"))
    files = {str(item) for item in data.get("files", []) if not is_secret(str(item))}
    mods = data.get("mods")
    # "mods" is the author's decision about every pack mod: anything missing
    # from "keep" is removed. A selection file written without that key must
    # never be read as "remove every mod", so it leaves the pack mods alone.
    has_mods = isinstance(mods, dict)
    mods = mods if has_mods else {}
    keep = {str(item) for item in mods.get("keep", [])}
    add = {str(item) for item in mods.get("add", [])}
    instance = Path(data["instance"]) if data.get("instance") else None
    return files, keep, add, instance, has_mods


def publish_root() -> Path | None:
    """The folder that is published to players, or None for the old setup.

    The author plays in his own instance and edits his own configs there. Mixing
    that instance with the pack meant his private settings could reach every
    player on the next publish. PUBLISH_DIR keeps a separate copy of exactly
    what players get; the instance is only read when a file is ticked by hand.
    """
    raw = setting("PUBLISH_DIR").strip()
    if not raw:
        return None
    return Path(raw).expanduser()


def bootstrap_publish_dir(pack_root: Path, target: Path) -> None:
    """First run: seed the publish folder from the pack, not from the instance."""
    if target.is_dir() and any(target.iterdir()):
        return
    target.mkdir(parents=True, exist_ok=True)
    copied = 0
    for folder in ("config", "defaultconfigs", "resourcepacks", "shaderpacks", "emotes"):
        source = pack_root / folder
        if not source.is_dir():
            continue
        for item in sorted(source.rglob("*")):
            if not item.is_file():
                continue
            rel = item.relative_to(pack_root)
            if hidden(rel) or is_secret(rel):
                continue
            dest = target / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(item, dest)
            copied += 1
    print(f"Папка публикации создана из пака: {target} ({copied} файлов)", flush=True)


def sync_selected_files(pack_root: Path, source_root: Path, files: set[str],
                        personal_root: Path | None = None) -> None:
    """Copy selected configs, packs, emotes and client files into the pack.

    instance.zip/configs.zip only help fresh installs. Existing players receive
    updates through PackSync from the pack index, so the same files have to be
    written into packwiz as well. Files come from the publish folder; the
    author's instance is only read for a file he ticked there on purpose, and
    that file is copied into the publish folder so later edits to his own copy
    no longer reach players.
    """
    prefixes = ("config/", "defaultconfigs/", "resourcepacks/", "shaderpacks/", "emotes/")
    copied = 0
    adopted = 0
    for rel in sorted(files):
        if is_secret(rel):
            continue
        if rel not in ("options.txt", "servers.dat") and not rel.startswith(prefixes):
            continue
        src = source_root / rel
        if not src.is_file() and personal_root is not None:
            candidate = personal_root / rel
            if candidate.is_file():
                src = candidate
                dest = source_root / rel
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(candidate, dest)
                adopted += 1
        if not src.is_file():
            print(f"  пропущен (нет в папке публикации): {rel}", flush=True)
            continue
        target = pack_root / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, target)
        copied += 1

        # Emotecraft keeps the icon next to the binary emote; publish both.
        if rel.startswith("emotes/") and rel.endswith(".emotecraft"):
            icon = src.with_suffix(".png")
            if icon.is_file():
                shutil.copy2(icon, target.with_suffix(".png"))
                copied += 1

    print(f"В пак добавлено файлов: {copied}" + (f" (из инстанса взято {adopted})" if adopted else ""),
          flush=True)


def apply_mod_selection(pack_root: Path, instance: Path, keep: set[str], add: set[str]) -> None:
    pack_mods = pack_root / "mods"
    removed = 0
    if pack_mods.is_dir():
        for item in list(pack_mods.iterdir()):
            is_metafile = item.name.endswith(".pw.toml")
            if not item.is_file() or not (is_metafile or item.suffix == ".jar"):
                continue
            rel = f"mods/{item.name}"
            if rel not in keep:
                item.unlink()
                removed += 1

    copied = 0
    for rel in sorted(add):
        source = instance / "minecraft" / rel
        target = pack_root / rel
        if not source.is_file():
            print(f"  пропущен (нет файла): {rel}", flush=True)
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
        copied += 1

    print(f"Моды: оставлено/добавлено {len(keep) + copied}, удалено {removed}", flush=True)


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
        try:
            sftp.stat("mods")
        except OSError:
            sftp.mkdir("mods")
        local = {jar.name: jar for jar in sorted(mods.glob("*.jar"))}
        uploaded = 0
        for name, jar in local.items():
            remote = f"mods/{name}"
            # A same-size file can still be a different build, so our own mods
            # are compared by content; the rest by size to avoid downloading
            # every jar of the pack on each publish.
            own = name.startswith("berryauth-") or name.startswith("berrytrip-")
            try:
                same = sftp.stat(remote).st_size == jar.stat().st_size
            except OSError:
                same = False
            if same and own:
                digest = hashlib.sha256(jar.read_bytes()).hexdigest()
                with sftp.open(remote, "rb") as handle:
                    same = hashlib.sha256(handle.read()).hexdigest() == digest
            if same:
                continue
            print(f"  -> {remote}", flush=True)
            sftp.put(str(jar), remote)
            uploaded += 1

        # The server kept every jar it ever received: an updated berryauth used
        # to leave the previous version next to the new one, and two copies of
        # one mod make NeoForge refuse to start. Only files this project ships
        # are deleted; dedicated-server extras stay untouched.
        removed = 0
        for entry in sftp.listdir_attr("mods"):
            name = entry.filename
            if name in local or not name.endswith(".jar"):
                continue
            if not (name.startswith("berryauth-") or name.startswith("berrytrip-")):
                continue
            print(f"  x  mods/{name} (больше не в сборке)", flush=True)
            sftp.remove(f"mods/{name}")
            removed += 1

        print(f"На сервер загружено jar: {uploaded}, удалено устаревших: {removed}", flush=True)
    finally:
        sftp.close()
        transport.close()


# --- instance backups ------------------------------------------------------

BACKUP_ROOT = HERE / "backups"
# A backup covers the build, not the whole game folder: worlds, logs,
# screenshots, caches and the developer's checkout are not pack content and
# would turn a snapshot into gigabytes. BACKUP_DIRS in .env replaces the list.
BACKUP_DIRS = (
    "mods",
    "config",
    "defaultconfigs",
    "resourcepacks",
    "shaderpacks",
    "emotes",
    "kubejs",
    "scripts",
    "patchouli_books",
    "openloader",
    "local",
)
BACKUP_FILES = ("options.txt", "servers.dat", "packwiz-installer-bootstrap.jar")


def backup_keep() -> int:
    try:
        return max(1, int(setting("BACKUP_KEEP", "10")))
    except ValueError:
        return 10


def instance_files(instance: Path):
    """Yield (relative path, file) for everything a rollback needs.

    BACKUP_DIRS in .env decides which game folders count; the instance's own
    files are always included.
    """
    for name in ("instance.cfg", "mmc-pack.json", "README.txt", "icon.png"):
        path = instance / name
        if path.is_file():
            yield Path(name), path

    mc = instance / "minecraft"
    if not mc.is_dir():
        return

    configured = [part.strip() for part in setting("BACKUP_DIRS", "").split(",") if part.strip()]
    for folder in configured or BACKUP_DIRS:
        root = mc / folder
        if not root.is_dir():
            continue
        for item in sorted(root.rglob("*")):
            if not item.is_file():
                continue
            rel = Path("minecraft") / item.relative_to(mc)
            if hidden(item.relative_to(mc)) or is_secret(rel):
                continue
            if item.suffix.lower() in (".log", ".tmp"):
                continue
            yield rel, item

    for name in BACKUP_FILES:
        path = mc / name
        if path.is_file() and not is_secret(name):
            yield Path("minecraft") / name, path


def backup_dirs() -> list[Path]:
    if not BACKUP_ROOT.is_dir():
        return []
    return sorted(
        (item for item in BACKUP_ROOT.iterdir() if (item / "instance").is_dir()),
        key=lambda item: item.name,
        reverse=True,
    )


def latest_backup() -> Path | None:
    dirs = backup_dirs()
    return dirs[0] if dirs else None


def create_backup(instance: Path, selection: Path | None, prune: bool = True) -> Path | None:
    """Snapshot the instance before the pack is rewritten.

    Publishing copies files out of the instance and removes mods from the pack,
    so without a snapshot the previous build exists only in git (and not at all
    for configs). Unchanged files are hard-linked to the previous snapshot, so a
    new backup takes seconds and only costs the size of what actually changed.
    """
    if setting("BACKUP_SKIP", "").lower() in ("1", "true", "yes"):
        print("Бекап пропущен (BACKUP_SKIP).", flush=True)
        return None
    if not (instance / "minecraft").is_dir():
        print(f"Бекап не создан: нет папки minecraft в {instance}", flush=True)
        return None

    BACKUP_ROOT.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y-%m-%d_%H-%M-%S")
    target = BACKUP_ROOT / stamp
    suffix = 1
    while target.exists():
        target = BACKUP_ROOT / f"{stamp}-{suffix}"
        suffix += 1
    previous = latest_backup()
    # Hard links may only be borrowed from a snapshot of the same instance:
    # another instance can hold a file with the same name, size and mtime.
    reuse = False
    if previous is not None:
        try:
            prev = json.loads((previous / "manifest.json").read_text(encoding="utf-8-sig"))
            reuse = Path(prev.get("instance", "")).resolve() == instance.resolve()
        except (OSError, ValueError):
            reuse = False
    target.mkdir()

    files = 0
    total = 0
    for rel, source in instance_files(instance):
        dest = target / "instance" / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        stat = source.stat()
        linked = False
        if reuse and previous is not None:
            old = previous / "instance" / rel
            try:
                old_stat = old.stat()
            except OSError:
                old_stat = None
            # copy2 keeps the source mtime, so equal size and mtime means the
            # same content and the file can be shared with the older backup.
            if old_stat and old_stat.st_size == stat.st_size and old_stat.st_mtime_ns == stat.st_mtime_ns:
                try:
                    os.link(old, dest)
                    linked = True
                except OSError:
                    linked = False
        if not linked:
            shutil.copy2(source, dest)
        files += 1
        total += stat.st_size

    manifest = {
        "time": time.strftime("%Y-%m-%d %H:%M:%S"),
        "instance": str(instance),
        "files": files,
        "bytes": total,
        "selection": selection.name if selection else "",
        # Filled in after a successful publish, so the editor can tell a plain
        # snapshot from the state that is live for players right now.
        "published": False,
        "reason": "publish" if selection else "manual",
    }
    (target / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    if selection and selection.is_file():
        shutil.copy2(selection, target / "selection.json")

    # A restore snapshot must not delete the very backup it is about to read,
    # so it is added without pruning; the next publish trims the list.
    if prune:
        keep = backup_keep()
        for old in backup_dirs()[keep:]:
            shutil.rmtree(old, ignore_errors=True)

    print(f"Бекап инстанса: {target} ({files} файлов, {total / 1048576:.1f} МБ)", flush=True)
    return target


def update_manifest(backup: Path | None, **values) -> None:
    if backup is None:
        return
    manifest = backup / "manifest.json"
    try:
        data = json.loads(manifest.read_text(encoding="utf-8-sig"))
    except (OSError, ValueError):
        return
    data.update(values)
    manifest.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")


def mark_published(backup: Path | None, pack_root: Path) -> None:
    """Record that this snapshot is what players now run."""
    if backup is None:
        return
    commit = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=str(pack_root),
                            capture_output=True, text=True).stdout.strip()
    version = ""
    try:
        text = (pack_root / "pack.toml").read_text(encoding="utf-8-sig")
        found = re.search(r'(?m)^version\s*=\s*"([^"]+)"', text)
        version = found.group(1) if found else ""
    except OSError:
        pass
    update_manifest(backup, published=True, publishedAt=time.strftime("%Y-%m-%d %H:%M:%S"),
                    packCommit=commit, packVersion=version)


def restore_backup(name: str, instance: Path) -> int:
    if not name or "/" in name or "\\" in name or name in (".", ".."):
        raise SystemExit(f"Некорректное имя бекапа: {name}")
    source = BACKUP_ROOT / name / "instance"
    if not source.is_dir():
        raise SystemExit(f"Бекап не найден: {BACKUP_ROOT / name}")
    if not (instance / "instance.cfg").is_file():
        raise SystemExit(f"Инстанс не найден: {instance}")

    # Make the restore itself undoable: the state that is about to be replaced
    # becomes a snapshot too.
    create_backup(instance, None, prune=False)

    restored = 0
    for item in sorted(source.rglob("*")):
        if not item.is_file():
            continue
        rel = item.relative_to(source)
        dest = instance / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(item, dest)
        restored += 1
    update_manifest(BACKUP_ROOT / name, restoredAt=time.strftime("%Y-%m-%d %H:%M:%S"))
    print(f"Бекап {name}: восстановлено файлов {restored}.", flush=True)
    return 0


def list_backups() -> int:
    dirs = backup_dirs()
    if not dirs:
        print("Бекапов пока нет.", flush=True)
        return 0
    for item in dirs:
        data = {}
        manifest = item / "manifest.json"
        if manifest.is_file():
            data = json.loads(manifest.read_text(encoding="utf-8-sig"))
        print(
            f"{item.name}  {data.get('files', '?')} файлов  {int(data.get('bytes', 0)) / 1048576:.1f} МБ",
            flush=True,
        )
    return 0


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
    parser = argparse.ArgumentParser(description="Publish the BerryTrip instance")
    parser.add_argument("--selection", type=Path, help="JSON written by the publish editor")
    parser.add_argument("--restore", metavar="NAME", help="Restore the instance from a backup")
    parser.add_argument("--backup", action="store_true", help="Snapshot the instance and exit")
    parser.add_argument("--instance", type=Path, help="Instance folder to snapshot or restore")
    parser.add_argument("--list-backups", action="store_true", help="List instance backups")
    args = parser.parse_args()

    if args.list_backups:
        return list_backups()

    pack_root = Path(setting("PACKWIZ_DIR")).expanduser()
    files: set[str] | None = None
    chosen_instance: Path | None = None
    has_mods = False
    if args.selection:
        files, keep, add, chosen_instance, has_mods = read_selection(args.selection)

    # The editor may run against the installed instance while INSTANCE_DIR in
    # .env points at the developer copy; the selection carries the real path.
    instance = chosen_instance or Path(setting("INSTANCE_DIR")).expanduser()
    if args.instance:
        instance = args.instance.expanduser()
    # Backups only touch the instance, so they need neither the pack nor the
    # rest of the publishing setup.
    if args.restore:
        return restore_backup(args.restore, instance)
    if args.backup:
        return 0 if create_backup(instance, args.selection) is not None else 1

    if not (pack_root / "pack.toml").is_file():
        raise SystemExit(f"PACKWIZ_DIR не похож на пак: {pack_root}")
    if not (instance / "instance.cfg").is_file():
        raise SystemExit(f"Инстанс не найден: {instance}")

    # Snapshot before anything is copied or removed: this is the state the
    # author can roll back to after the pack has moved on.
    backup = create_backup(instance, args.selection)

    # Players receive the publish folder, never the author's own instance.
    personal_root = instance / "minecraft"
    source = personal_root
    publish = publish_root()
    if publish is not None:
        bootstrap_publish_dir(pack_root, publish)
        source = publish

    if args.selection:
        if has_mods:
            apply_mod_selection(pack_root, instance, keep, add)
        else:
            print("В выборе нет списка модов: моды пака оставлены как есть.", flush=True)
        sync_selected_files(pack_root, source, files, personal_root if publish is not None else None)
    else:
        print("Выбор не передан: публикую все клиентские файлы, моды пака не меняю.", flush=True)

    build_instance_zip(instance, source, pack_root / "launcher" / "instance.zip", files)
    build_configs_zip(source, pack_root / "launcher" / "configs.zip", files)
    run([packwiz_exe(), "refresh"], pack_root)
    upload_mods(pack_root)
    publish_repo(pack_root)
    mark_published(backup, pack_root)
    print("Готово: пак обновлён, сайт пересоберётся за ~1 минуту.", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
