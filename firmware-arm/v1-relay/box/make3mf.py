#!/usr/bin/env python3
"""The lid and its logo as ONE object of two parts, in a 3MF: a multi-colour
slicer (Bambu Studio, OrcaSlicer, PrusaSlicer) opens it with the logo
already in its pocket, a filament for each part (Clara, 2026-12-22: "tu ne
peux pas faire l'incrustation dans le couvercle ?").

    python3 make3mf.py out/relay-lid.stl out/relay-logo.stl out/relay-lid-logo.3mf
"""
import struct
import sys
import zipfile


def read_stl(path):
    data = open(path, "rb").read()
    tris = []
    if data[:5] == b"solid" and b"facet" in data[:400]:
        v = []
        for line in data.decode().splitlines():
            p = line.split()
            if p and p[0] == "vertex":
                v.append(tuple(float(x) for x in p[1:4]))
                if len(v) == 3:
                    tris.append(v)
                    v = []
    else:
        n = struct.unpack_from("<I", data, 80)[0]
        for i in range(n):
            f = struct.unpack_from("<12f", data, 84 + i * 50)
            tris.append([f[3:6], f[6:9], f[9:12]])
    return tris


def mesh(tris):
    index, verts, faces = {}, [], []
    for t in tris:
        ids = []
        for p in t:
            k = tuple(round(c, 5) for c in p)
            if k not in index:
                index[k] = len(verts)
                verts.append(k)
            ids.append(index[k])
        if len(set(ids)) == 3:
            faces.append(ids)
    vx = "".join(f'<vertex x="{x}" y="{y}" z="{z}"/>' for x, y, z in verts)
    tx = "".join(f'<triangle v1="{a}" v2="{b}" v3="{c}"/>' for a, b, c in faces)
    return f"<mesh><vertices>{vx}</vertices><triangles>{tx}</triangles></mesh>"


def main(lid, logo, out):
    model = (
        '<?xml version="1.0" encoding="UTF-8"?>'
        '<model unit="millimeter" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02">'
        "<resources>"
        f'<object id="1" name="lid" type="model">{mesh(read_stl(lid))}</object>'
        f'<object id="2" name="logo" type="model">{mesh(read_stl(logo))}</object>'
        '<object id="3" name="relay-lid" type="model"><components>'
        '<component objectid="1"/><component objectid="2"/></components></object>'
        "</resources>"
        '<build><item objectid="3"/></build></model>'
    )
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("[Content_Types].xml",
                   '<?xml version="1.0" encoding="UTF-8"?>'
                   '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
                   '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
                   '<Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/>'
                   "</Types>")
        z.writestr("_rels/.rels",
                   '<?xml version="1.0" encoding="UTF-8"?>'
                   '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
                   '<Relationship Target="/3D/3dmodel.model" Id="rel0" '
                   'Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/>'
                   "</Relationships>")
        z.writestr("3D/3dmodel.model", model)


if __name__ == "__main__":
    main(*sys.argv[1:4])
