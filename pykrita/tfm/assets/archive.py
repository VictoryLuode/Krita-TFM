"""Portable editable assets. Never extract archive paths to the filesystem."""
import json
import os
import shutil
import tempfile
import zipfile
import zlib

from .store import AssetError, _check_layer_metadata

MAX_BYTES = 1024 * 1024 * 1024
MAX_INDEX = 16 * 1024 * 1024


def walk(node, depth=0):
    if not isinstance(node, dict) or depth > 34:
        raise AssetError("Invalid asset tree.")
    yield node
    if "coverage" in node:
        yield from walk(node["coverage"], depth + 1)
    for key in ("children", "masks"):
        for child in node.get(key, []):
            yield from walk(child, depth + 1)


def read(path, index_only=False, preview=False, byte_limit=MAX_BYTES):
    try:
        with zipfile.ZipFile(path) as archive:
            names = archive.namelist()
            if len(names) > 4096 or len(set(names)) != len(names):
                raise AssetError("Invalid asset entries.")
            if archive.getinfo("layers.json").file_size > MAX_INDEX:
                raise AssetError("Layer index too large.")
            data = json.loads(archive.read("layers.json"))
            if data.get("version") != 1 or data["layer"].get("kind") not in ("paintlayer", "filterlayer", "grouplayer"):
                raise AssetError("Unsupported asset version or layer.")
            layer = data["layer"]
            _check_layer_metadata(layer)
            remaining = min(byte_limit, MAX_BYTES)
            for node in walk(layer):
                if "_binary" in node:
                    raise AssetError("Invalid embedded data.")
                name = node.pop("blob", None)
                if name is None and node.get("width") and not any(
                        node.get(k) for k in ("pixels", "png", "raw_zlib")):
                    raise AssetError("Missing pixel block.")
                if name is not None:
                    info = archive.getinfo(name)
                    remaining -= info.file_size
                    if not name.startswith("data/") or remaining < 0:
                        raise AssetError("Invalid pixel block.")
                    if not index_only:
                        if preview:
                            # Verify the CRC without retaining a second copy of every layer.
                            with archive.open(info) as stream:
                                while stream.read(1048576):
                                    pass
                        else:
                            node["_binary"] = archive.read(info)
            if preview:
                if archive.getinfo("preview.png").file_size > 512 * 1024 * 1024:
                    raise AssetError("Invalid preview.")
                return layer, archive.read("preview.png")
            return layer
    except (OSError, AttributeError, KeyError, ValueError, TypeError, RuntimeError,
            RecursionError, EOFError, zlib.error, zipfile.BadZipFile) as error:
        raise AssetError("Cannot read editable asset: " + os.path.basename(path)) from error


def save(path, layer, image, cancelled):
    """Write detached data in a private directory. Publish the image last."""
    if cancelled.is_set():
        return False
    import copy
    # Byte strings are immutable, so copying the tree does not duplicate pixels.
    layer = copy.deepcopy(layer)
    with tempfile.TemporaryDirectory(dir=os.path.dirname(path), prefix=".tfm-") as tmp:
        png = os.path.join(tmp, "preview.png")
        package = os.path.join(tmp, "asset.tfmasset")
        if not image.save(png, "PNG"):
            raise AssetError("Cannot encode the asset preview.")
        with zipfile.ZipFile(package, "w") as archive:
            if os.path.getsize(png) > 512 * 1024 * 1024:
                raise AssetError("Preview too large.")
            archive.write(png, "preview.png")
            for index, node in enumerate(walk(layer)):
                block = node.pop("_binary", None)
                if block is not None:
                    node["blob"] = "data/%d.bin" % index
                    info = zipfile.ZipInfo(node["blob"])
                    info.compress_type = zipfile.ZIP_DEFLATED
                    info.compress_level = 1
                    with archive.open(info, "w") as dest:
                        for start in range(0, len(block), 1048576):
                            if cancelled.is_set():
                                return
                            dest.write(memoryview(block)[start:start + 1048576])
            index_data = json.dumps(dict(version=1, layer=layer), ensure_ascii=False).encode()
            if len(index_data) > MAX_INDEX:
                raise AssetError("Layer index too large.")
            archive.writestr("layers.json", index_data)
        if not cancelled.is_set():
            read(package, index_only=True)
            publish(path, png, package)
            return True


def publish(path, png, package, tags=None):
    # Exclusive creation also handles concurrent saves choosing the same name.
    created = []
    try:
        if any(os.path.lexists(path + ext) for ext in ("", ".json", ".tfm-tags.json")):
            raise FileExistsError(path)
        if tags:
            with open(path + ".tfm-tags.json", "x", encoding="utf-8") as stream:
                created.append(stream.name)
                json.dump(tags, stream, ensure_ascii=False)
        for source, target in ((package, path + ".tfmasset"), (png, path)):
            with open(source, "rb") as src, open(target, "xb") as dst:
                created.append(target)
                shutil.copyfileobj(src, dst)
    except Exception:
        for target in reversed(created):
            os.remove(target)
        raise
