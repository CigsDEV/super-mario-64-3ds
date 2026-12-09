"""Match real Old 3DS gallery captures to the corresponding artwork in the owner's EU ROM."""
from collections import Counter
import argparse
import csv
import hashlib
import json
from pathlib import Path
import sys

import cv2 as cv
import numpy as np
from ndspy import lz10
from ndspy.rom import NintendoDSRom
from PIL import Image

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools/native_renderer"))
from cook_model import texture_rgba


def originals(rom_path, catalog, detector):
    raw = rom_path.read_bytes()
    if hashlib.sha1(raw).hexdigest() != json.loads((ROOT / "reference-native.lock.json").read_text())["ROM_SHA1"]:
        raise ValueError("Expected the verified European DS ROM")
    rom = NintendoDSRom(raw)
    result = {}
    for row in catalog["pictures"]:
        bank = row["bank"]
        if row["mismatch_pixels"] or rom.filenames.filenameOf(bank) != row["asset"]:
            raise ValueError("ROM asset and verified CIA texture catalogue disagree")
        packed = rom.files[bank]
        bmd = lz10.decompress(packed[4:]) if packed.startswith(b"LZ77") else packed
        width, height, rgba = texture_rgba(bmd, 0, 0)
        if (width, height) != (128, 128):
            raise ValueError("Unexpected painting texture dimensions")
        art = Image.frombytes("RGBA", (width,height), rgba)
        reference = Image.new("RGB", art.size, (35,35,35))
        reference.paste(art, mask=art.getchannel("A"))
        src = np.asarray(reference)
        result[row["picture"]] = (src, *features(src, detector))
    return result


def features(img, detector):
    return detector.detectAndCompute(cv.cvtColor(img, cv.COLOR_RGB2GRAY), None)


def locate(image, detected, reference):
    src, points, desc = reference
    screen_points, screen_desc = detected
    if desc is None or screen_desc is None or len(screen_points) < 2:
        return None
    pairs = cv.BFMatcher(cv.NORM_L2).knnMatch(desc, screen_desc, k=2)
    good = [p for p,q in pairs if p.distance < .76 * q.distance]
    if len(good) < 8:
        return None
    a = np.float32([points[m.queryIdx].pt for m in good])
    b = np.float32([screen_points[m.trainIdx].pt for m in good])
    transform, keep = cv.findHomography(a,b,cv.RANSAC,2.5)
    if transform is None:
        return None
    keep = keep.ravel().astype(bool)
    if keep.sum() < .55 * len(good):
        return None
    return verify_face(image, src, transform, a[keep])


def verify_face(image, src, transform, inliers):
    if len(inliers) < 8 or cv.contourArea(cv.convexHull(inliers)) < .11 * 128**2:
        return None
    bounds = np.float32([[0,0],[127,0],[127,127],[0,127]]).reshape(-1,1,2)
    quad = cv.perspectiveTransform(bounds,transform).reshape(-1,2)
    if not np.isfinite(quad).all() or not cv.isContourConvex(quad) or cv.contourArea(quad,oriented=True) < 225:
        return None
    inverse = cv.invert(transform)[1]
    recovered = cv.warpPerspective(image,inverse,(128,128))
    visible = cv.warpPerspective(np.full(image.shape[:2],255,np.uint8),inverse,(128,128)) == 255
    original = src[visible].astype(float)
    observed = recovered[visible].astype(float)
    if len(observed) < 4096 or np.any(original.std(axis=0) < 2) or np.any(observed.std(axis=0) < 2):
        return None
    corr = np.mean([np.corrcoef(original[:,i], observed[:,i])[0,1] for i in range(3)])
    if corr < .58:
        return None
    return dict(inliers=len(inliers), rgb_correlation=round(float(corr),3),
                artwork_inside_lcd=bool(((quad >= 0) & (quad <= [399,239])).all()),
                corners=quad.round(1).tolist())


def repeated_faces(image, detected, reference, count):
    # Three matching canvases hang together in the ship room. Match each LCD
    # feature to the original, so a second copy cannot cancel the first by tying.
    src, points, desc = reference
    screen_points, screen_desc = detected
    if desc is None or len(desc) < 2 or screen_desc is None:
        return []
    pairs = cv.BFMatcher(cv.NORM_L2).knnMatch(screen_desc, desc, k=2)
    good = [first for first, second in pairs if first.distance < .76 * second.distance]
    a = np.float32([points[m.trainIdx].pt for m in good])
    b = np.float32([screen_points[m.queryIdx].pt for m in good])
    faces = []
    for _ in range(count):
        if len(a) < 8:
            break
        transform, keep = cv.findHomography(a, b, cv.RANSAC, 2.5)
        if transform is None:
            break
        keep = keep.ravel().astype(bool)
        if keep.sum() < 8:
            break
        face = verify_face(image, src, transform, a[keep])
        if face:
            faces.append(face)
        a, b = a[~keep], b[~keep]
    return faces


def analyze(folder, inventory, references, detector):
    receipt = json.loads((folder / "receipt.json").read_text())
    if folder.name != receipt["run"]:
        raise ValueError("Receipt belongs to a different run")
    files = receipt["files"]
    for name, data in files.items():
        path = folder / name
        if path.stat().st_size != data["bytes"] or hashlib.sha256(path.read_bytes()).hexdigest() != data["sha256"]:
            raise ValueError(f"Receipt mismatch for {name}")
    for name in ("visual.csv","gallery.csv"):
        if name not in files:
            raise ValueError(f"Unsealed {name}")
    with (folder / "visual.csv").open() as stream:
        captures = list(csv.DictReader(stream))
    by_action = {r["action"]:r for r in captures}
    if len(by_action) != len(captures):
        raise ValueError("Duplicate capture label")
    in_room = Counter((s["level"], s["area"], int(s["picture"])) for s in inventory)
    views = []
    visited = set()
    with (folder / "gallery.csv").open() as stream:
        for index,level,area,view,label,x,y,z,px,py,pz,ok in csv.reader(stream):
            i = int(index)
            if not 0 <= i < len(inventory):
                raise ValueError(f"Unknown site {i}")
            site = inventory[i]
            key = (i,int(view))
            if (key in visited or [level,area,x,y,z] != [site[k] for k in ("level","area","x","y","z")] or
                    label != f"a{int(area):02}-p{i:02}-v{int(view)}" or ok not in ("0","1")):
                raise ValueError(f"Invalid or repeated gallery observation {label}")
            visited.add(key)
            row = dict(site=i, level=int(level), area=int(area), view=int(view),
                       player_fixed=[int(px),int(py),int(pz)], picture=int(site["picture"]), captured=ok=="1")
            if row["captured"]:
                capture = by_action[label]
                if [capture[k] for k in ("level","observed_level","area","complete")] != [level,level,area,"1"]:
                    raise ValueError(f"Capture outside requested area {label}")
                for screen, dims in (("bottom",(320,240)), ("top",(400,240))):
                    name = f"lcd-{int(level):02}-{label}-{screen}.png"
                    if name not in files:
                        raise ValueError(f"Unsealed image {name}")
                    with Image.open(folder / name) as im:
                        if im.size != dims or im.format != "PNG":
                            raise ValueError(f"Invalid LCD capture {name}")
                        if screen == "top":
                            image = np.asarray(im.convert("RGB"))
                row["frame"] = int(capture["render_frame"])
                detected = features(image, detector)
                row["matches"] = {pic:match for pic,ref in references.items()
                                  if (match := locate(image, detected,ref)) is not None}
                count = in_room[level, area, row["picture"]]
                if count > 1:
                    row["copies_of_expected_art"] = repeated_faces(image, detected, references[row["picture"]], count)
            views.append(row)
    return dict(run=receipt["run"],source_sha256=receipt["source_sha256"],views=views,
                missing_sites=sorted(set(range(len(inventory))) - {r["site"] for r in views if r["captured"]}))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("run", type=Path)
    cli.add_argument("--rom", type=Path, default=ROOT / "local/mario.nds")
    cli.add_argument("--catalog", type=Path, default=ROOT / "build/forge-gameplay/cuadros-texturas-build153.json")
    cli.add_argument("--output", type=Path, required=True)
    args = cli.parse_args()
    cv.setRNGSeed(13)
    detector = cv.SIFT_create(contrastThreshold=.012)
    references = originals(args.rom,json.loads(args.catalog.read_text()),detector)
    with (ROOT / "docs/cuadros-old3ds.csv").open() as stream:
        inventory = list(csv.DictReader(stream))
    report = analyze(args.run,inventory,references,detector)
    args.output.write_text(json.dumps(report,indent=2)+"\n")
    print(f"{sum(r['captured'] for r in report['views'])} complete LCD pairs, {len(report['missing_sites'])} sites without a captured view")
