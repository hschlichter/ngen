#!/usr/bin/env python3
"""Writes sphere.usda beside this script: the cluster LOD crack-test sphere.

A closed geodesic sphere of 98,000 triangles (each icosahedron face split into a 70 x 70 grid), radius 10 m, centred 10 m above the origin.
Two GeomSubsets, one per hemisphere, each bound to a material of its own, so a DAG's locked submesh border is tested. Texture coordinates are
equirectangular, with a seam along the meridian where u wraps: the vertices there are split (faceVarying, indexed), so attribute-aware
simplification across a seam is tested. The southern material samples a checker texture, so a seam that tears shows.

Plain Python 3, no OpenUSD; no arguments; the same bytes on every run.
"""

import math
import os

SUBDIVISIONS = 70
RADIUS = 10.0
CENTER_Y = 10.0


def icosahedron():
    t = (1.0 + math.sqrt(5.0)) / 2.0
    points = [
        (-1.0, t, 0.0),
        (1.0, t, 0.0),
        (-1.0, -t, 0.0),
        (1.0, -t, 0.0),
        (0.0, -1.0, t),
        (0.0, 1.0, t),
        (0.0, -1.0, -t),
        (0.0, 1.0, -t),
        (t, 0.0, -1.0),
        (t, 0.0, 1.0),
        (-t, 0.0, -1.0),
        (-t, 0.0, 1.0),
    ]
    faces = [
        (0, 11, 5),
        (0, 5, 1),
        (0, 1, 7),
        (0, 7, 10),
        (0, 10, 11),
        (1, 5, 9),
        (5, 11, 4),
        (11, 10, 2),
        (10, 7, 6),
        (7, 1, 8),
        (3, 9, 4),
        (3, 4, 2),
        (3, 2, 6),
        (3, 6, 8),
        (3, 8, 9),
        (4, 9, 5),
        (2, 4, 11),
        (6, 2, 10),
        (8, 6, 7),
        (9, 8, 1),
    ]
    return points, faces


def normalize(v):
    length = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
    return (v[0] / length, v[1] / length, v[2] / length)


def build():
    corners, faces = icosahedron()
    # Grid points on each face are keyed by their integer barycentric position on the icosahedron's edges and corners, so faces that share
    # an edge share its points exactly and the sphere is closed.
    point_index = {}
    directions = []

    def point(face, i, j):
        a, b, c = faces[face]
        k = SUBDIVISIONS - i - j
        # A point's key: the icosahedron corners it lies between, with their weights, sorted so both faces of an edge agree.
        weights = sorted([(a, k), (b, i), (c, j)])
        key = tuple((corner, weight) for corner, weight in weights if weight != 0)
        if key in point_index:
            return point_index[key]
        x = 0.0
        y = 0.0
        z = 0.0
        for corner, weight in key:
            x += corners[corner][0] * weight
            y += corners[corner][1] * weight
            z += corners[corner][2] * weight
        point_index[key] = len(directions)
        directions.append(normalize((x, y, z)))
        return point_index[key]

    triangles = []
    for face in range(len(faces)):
        for i in range(SUBDIVISIONS):
            for j in range(SUBDIVISIONS - i):
                p0 = point(face, i, j)
                p1 = point(face, i + 1, j)
                p2 = point(face, i, j + 1)
                triangles.append((p0, p1, p2))
                if i + j < SUBDIVISIONS - 1:
                    p3 = point(face, i + 1, j + 1)
                    triangles.append((p1, p3, p2))
    return directions, triangles


def uv_of(direction):
    u = math.atan2(direction[2], direction[0]) / (2.0 * math.pi) + 0.5
    v = math.acos(max(-1.0, min(1.0, direction[1]))) / math.pi
    return u, 1.0 - v


def corner_uvs(directions, triangle):
    uvs = [uv_of(directions[p]) for p in triangle]
    # A pole has no longitude: it takes the mean u of the triangle's other corners.
    for c in range(3):
        d = directions[triangle[c]]
        if abs(d[0]) < 1e-9 and abs(d[2]) < 1e-9:
            others = [uvs[o][0] for o in range(3) if o != c]
            uvs[c] = (sum(others) / 2.0, uvs[c][1])
    # A triangle across the seam: its corners near u = 0 move to u + 1, so it does not span the whole texture. These are the split vertices.
    us = [uv[0] for uv in uvs]
    if max(us) - min(us) > 0.5:
        uvs = [(uv[0] + 1.0 if uv[0] < 0.5 else uv[0], uv[1]) for uv in uvs]
    return uvs


def fmt(value):
    text = "%.6f" % value
    if text == "-0.000000":
        text = "0.000000"
    return text


def write(path):
    directions, triangles = build()

    st_values = []
    st_index = {}
    st_indices = []
    north = []
    south = []
    for f, triangle in enumerate(triangles):
        for uv in corner_uvs(directions, triangle):
            key = (fmt(uv[0]), fmt(uv[1]))
            if key not in st_index:
                st_index[key] = len(st_values)
                st_values.append(key)
            st_indices.append(st_index[key])
        centroid_y = sum(directions[p][1] for p in triangle)
        if centroid_y >= 0.0:
            north.append(f)
        else:
            south.append(f)

    lines = []
    lines.append("#usda 1.0")
    lines.append("(")
    lines.append('    defaultPrim = "World"')
    lines.append("    metersPerUnit = 1")
    lines.append('    upAxis = "Y"')
    lines.append(")")
    lines.append("")
    lines.append("# Generated by makesphere.py; do not edit.")
    lines.append('def Xform "World"')
    lines.append("{")
    lines.append('    def Scope "Looks"')
    lines.append("    {")
    lines.append('        def Material "North"')
    lines.append("        {")
    lines.append("            token outputs:surface.connect = </World/Looks/North/Surface.outputs:surface>")
    lines.append("")
    lines.append('            def Shader "Surface"')
    lines.append("            {")
    lines.append('                uniform token info:id = "UsdPreviewSurface"')
    lines.append("                color3f inputs:diffuseColor = (0.8, 0.3, 0.1)")
    lines.append("                token outputs:surface")
    lines.append("            }")
    lines.append("        }")
    lines.append("")
    lines.append('        def Material "South"')
    lines.append("        {")
    lines.append("            token outputs:surface.connect = </World/Looks/South/Surface.outputs:surface>")
    lines.append("")
    lines.append('            def Shader "Surface"')
    lines.append("            {")
    lines.append('                uniform token info:id = "UsdPreviewSurface"')
    lines.append("                color3f inputs:diffuseColor.connect = </World/Looks/South/Texture.outputs:rgb>")
    lines.append("                token outputs:surface")
    lines.append("            }")
    lines.append("")
    lines.append('            def Shader "Texture"')
    lines.append("            {")
    lines.append('                uniform token info:id = "UsdUVTexture"')
    lines.append("                asset inputs:file = @../layered/textures/checker.png@")
    lines.append("                float2 inputs:st.connect = </World/Looks/South/Reader.outputs:result>")
    lines.append("                float3 outputs:rgb")
    lines.append("            }")
    lines.append("")
    lines.append('            def Shader "Reader"')
    lines.append("            {")
    lines.append('                uniform token info:id = "UsdPrimvarReader_float2"')
    lines.append('                token inputs:varname = "st"')
    lines.append("                float2 outputs:result")
    lines.append("            }")
    lines.append("        }")
    lines.append("    }")
    lines.append("")
    lines.append('    def Mesh "Sphere"')
    lines.append("    {")
    lines.append("        int[] faceVertexCounts = [" + ", ".join("3" for _ in triangles) + "]")
    lines.append("        int[] faceVertexIndices = [" + ", ".join("%d, %d, %d" % t for t in triangles) + "]")
    lines.append("        point3f[] points = [" + ", ".join("(%s, %s, %s)" % (fmt(d[0] * RADIUS), fmt(d[1] * RADIUS + CENTER_Y), fmt(d[2] * RADIUS)) for d in directions) + "]")
    lines.append("        normal3f[] normals = [" + ", ".join("(%s, %s, %s)" % (fmt(d[0]), fmt(d[1]), fmt(d[2])) for d in directions) + "] (")
    lines.append('            interpolation = "vertex"')
    lines.append("        )")
    lines.append("        texCoord2f[] primvars:st = [" + ", ".join("(%s, %s)" % uv for uv in st_values) + "] (")
    lines.append('            interpolation = "faceVarying"')
    lines.append("        )")
    lines.append("        int[] primvars:st:indices = [" + ", ".join(str(i) for i in st_indices) + "]")
    lines.append('        uniform token subdivisionScheme = "none"')
    lines.append("")
    lines.append('        def GeomSubset "North" (')
    lines.append('            prepend apiSchemas = ["MaterialBindingAPI"]')
    lines.append("        )")
    lines.append("        {")
    lines.append('            uniform token elementType = "face"')
    lines.append('            uniform token familyName = "materialBind"')
    lines.append("            int[] indices = [" + ", ".join(str(f) for f in north) + "]")
    lines.append("            rel material:binding = </World/Looks/North>")
    lines.append("        }")
    lines.append("")
    lines.append('        def GeomSubset "South" (')
    lines.append('            prepend apiSchemas = ["MaterialBindingAPI"]')
    lines.append("        )")
    lines.append("        {")
    lines.append('            uniform token elementType = "face"')
    lines.append('            uniform token familyName = "materialBind"')
    lines.append("            int[] indices = [" + ", ".join(str(f) for f in south) + "]")
    lines.append("            rel material:binding = </World/Looks/South>")
    lines.append("        }")
    lines.append("    }")
    lines.append("}")
    lines.append("")

    with open(path, "w", newline="\n") as out:
        out.write("\n".join(lines))
    print("%s: %d points, %d triangles (%d north, %d south), %d texture coordinates" % (path, len(directions), len(triangles), len(north), len(south), len(st_values)))


if __name__ == "__main__":
    write(os.path.join(os.path.dirname(os.path.abspath(__file__)), "sphere.usda"))
