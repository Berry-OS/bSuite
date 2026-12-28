#!/usr/bin/env python3
# b3D
# Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
#
# bpy.py - Python for b3D: the names of Blender's bpy, bmesh, mathutils and gpu over the engine in
# scene.c, and the socket that the Blender MCP servers talk to.  b3d starts it as a child process:
# JSON lines on stdin and stdout.  Written from the published interface, without code of Blender.
import array, ast, base64, builtins, contextlib, io, itertools, json, math, os, queue, random, re, socket, struct, sys, tempfile, threading, time, traceback, types, zlib

VERSION = (4, 5, 0)

# ── the engine ────────────────────────────────────────────────────────
class EngineError(RuntimeError):
    pass

class Link:
    """requests to the engine and events from it"""
    def __init__(self):
        self.out = os.fdopen(os.dup(1), "w", encoding="utf-8", newline="\n")
        self.inp = os.fdopen(os.dup(0), "r", encoding="utf-8", errors="replace")
        self.replies, self.events, self.lock = queue.Queue(), queue.Queue(), threading.Lock()
        sys.stdout = sys.stderr
        threading.Thread(target=self.read, daemon=True).start()
    def read(self):
        for line in self.inp:
            try:
                m = json.loads(line)
            except ValueError as e:
                m = {"ok": 0, "err": f"unreadable answer: {e}: {line[max(0, getattr(e, 'pos', 0) - 40):][:80]!r}"}
            (self.events if "ev" in m else self.replies).put(m)
        os._exit(0)
    def send(self, m):
        with self.lock:
            self.out.write(json.dumps(m, separators=(",", ":")) + "\n")
            self.out.flush()
    def call(self, op, a=None):
        self.send({"op": op, "a": a or {}})
        m = self.replies.get()
        if not m.get("ok"):
            raise EngineError(m.get("err") or op)
        return m.get("r")

link = None
_notes = set()
def note(text):
    if text not in _notes:
        _notes.add(text)
        print("b3D: " + text)

def b64(raw):
    return base64.b64encode(raw).decode("ascii")

# ── mathutils ─────────────────────────────────────────────────────────
class _Seq:
    """numbers that may belong to something: a change is passed on"""
    __slots__ = ("_v", "_cb")
    def __len__(self): return len(self._v)
    def __iter__(self): return iter(list(self._v))
    def __getitem__(self, i): return type(self)._cut(self._v[i]) if isinstance(i, slice) else self._v[i]
    _cut = staticmethod(lambda v: list(v))
    def __setitem__(self, i, x):
        if isinstance(i, slice):
            self._v[i] = [float(q) for q in x]
        else:
            self._v[i] = float(x)
        self._tell()
    def _tell(self):
        if self._cb:
            self._cb(self._v)
    def _bind(self, cb):
        self._cb = cb
        return self
    def __eq__(self, o):
        try:
            return len(o) == len(self._v) and all(abs(a - b) < 1e-6 for a, b in zip(self._v, o))
        except TypeError:
            return False
    def __ne__(self, o): return not self == o
    def __hash__(self): return hash(tuple(self._v))
    def to_tuple(self, precision=None): return tuple(self._v) if precision is None else tuple(round(q, precision) for q in self._v)
    def copy(self): return type(self)(self._v)
    __copy__ = copy
    def __deepcopy__(self, memo): return self.copy()
    def __reduce__(self): return (type(self), (list(self._v),))
    def freeze(self): return self

def _comp(i):
    def g(self):
        try:
            return self._v[i]
        except IndexError:
            raise AttributeError(f"Vector.{'xyzw'[i]}: not enough dimensions") from None
    def s(self, x):
        self._v[i] = float(x)
        self._tell()
    return property(g, s)

class Vector(_Seq):
    __slots__ = ()
    def __init__(self, v=(0.0, 0.0, 0.0)):
        self._v = [float(q) for q in v]
        self._cb = None
        if len(self._v) < 2:
            raise ValueError("Vector: sequence must have at least 2 items")
    x, y, z, w = _comp(0), _comp(1), _comp(2), _comp(3)
    @classmethod
    def Fill(cls, n, f=0.0): return cls([f] * n)
    def __getattr__(self, n):
        if 2 <= len(n) <= 4 and all(c in "xyzw" for c in n):
            return Vector([self._v["xyzw".index(c)] for c in n])
        raise AttributeError(f"'Vector' object has no attribute '{n}'")
    def __setattr__(self, n, x):
        if 2 <= len(n) <= 4 and all(c in "xyzw" for c in n):
            for c, q in zip(n, x):
                self._v["xyzw".index(c)] = float(q)
            self._tell()
        else:
            object.__setattr__(self, n, x)
    def _same(self, o, what):
        if isinstance(o, (int, float)):
            raise TypeError(f"Vector {what} Vector: invalid type for this operation")
        if len(o) != len(self._v):
            raise ValueError(f"Vector {what}: vectors must have the same dimensions for this operation")
        return o
    def __add__(self, o): return Vector([a + b for a, b in zip(self._v, self._same(o, "addition"))])
    __radd__ = __add__
    def __sub__(self, o): return Vector([a - b for a, b in zip(self._v, self._same(o, "subtraction"))])
    def __rsub__(self, o): return Vector([b - a for a, b in zip(self._v, o)])
    def __mul__(self, o): return Vector([a * o for a in self._v]) if isinstance(o, (int, float)) or not hasattr(o, "__len__") else Vector([a * b for a, b in zip(self._v, o)])
    __rmul__ = __mul__
    def __truediv__(self, o): return Vector([a / o for a in self._v])
    def __neg__(self): return Vector([-a for a in self._v])
    def __pos__(self): return self.copy()
    def __iadd__(self, o): return self._put([a + b for a, b in zip(self._v, o)])
    def __isub__(self, o): return self._put([a - b for a, b in zip(self._v, o)])
    def __imul__(self, o): return self._put((self * o)._v)
    def __itruediv__(self, o): return self._put([a / o for a in self._v])
    def _put(self, v):
        self._v[:] = v
        self._tell()
        return self
    def __matmul__(self, o):
        if isinstance(o, Matrix):
            return o.transposed() @ self
        return self.dot(o)
    def __bool__(self): return any(self._v)
    def __lt__(self, o): return self.length < Vector(o).length
    def dot(self, o): return sum(a * b for a, b in zip(self._v, o))
    def cross(self, o):
        a, b = self._v, list(o)
        if len(a) == 2:
            return a[0] * b[1] - a[1] * b[0]
        return Vector((a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]))
    @property
    def length_squared(self): return sum(a * a for a in self._v)
    @property
    def length(self): return math.sqrt(self.length_squared)
    @length.setter
    def length(self, x):
        l = self.length
        self._put([a * x / l for a in self._v] if l else self._v)
    @property
    def magnitude(self): return self.length
    def normalized(self):
        l = self.length
        return Vector([a / l for a in self._v]) if l > 1e-30 else Vector([0.0] * len(self._v))
    def normalize(self): self._put(self.normalized()._v)
    def negate(self): self._put([-a for a in self._v])
    def zero(self): self._put([0.0] * len(self._v))
    def lerp(self, o, f): return Vector([a + (b - a) * f for a, b in zip(self._v, o)])
    def slerp(self, o, f, fallback=None):
        a, b = self.normalized(), Vector(o).normalized()
        t = math.acos(max(-1, min(1, a.dot(b))))
        return a.lerp(b, f) if t < 1e-6 else (a * math.sin((1 - f) * t) + b * math.sin(f * t)) / math.sin(t)
    def angle(self, o, fallback=None):
        l = self.length * Vector(o).length
        if l < 1e-30:
            if fallback is not None:
                return fallback
            raise ValueError("Vector.angle(other): zero length vectors have no valid angle")
        return math.acos(max(-1, min(1, self.dot(o) / l)))
    def angle_signed(self, o, fallback=None): return math.atan2(self._v[1] * o[0] - self._v[0] * o[1], self.dot(o))
    def project(self, o): return Vector(o) * (self.dot(o) / max(Vector(o).length_squared, 1e-30))
    def reflect(self, n):
        n = Vector(n).normalized()
        return self - n * (2 * self.dot(n))
    def rotate(self, r): self._put((_as_mat(r) @ self)._v)
    def rotation_difference(self, o):
        a, b = self.normalized(), Vector(o).normalized()
        c, d = a.cross(b), a.dot(b)
        if d < -0.999999:
            return Quaternion(a.orthogonal().normalized(), math.pi)
        return Quaternion((1 + d, c.x, c.y, c.z)).normalized()
    def orthogonal(self):
        a = self._v
        if len(a) == 2:
            return Vector((-a[1], a[0]))
        k = max(range(3), key=lambda i: abs(a[i]))
        return Vector((-a[1] - a[2], a[0], a[0]) if k == 0 else (a[1], -a[0] - a[2], a[1]) if k == 1 else (a[2], a[2], -a[0] - a[1]))
    def to_2d(self): return Vector(self._v[:2])
    def to_3d(self): return Vector((self._v + [0.0])[:3])
    def to_4d(self): return Vector((self._v + [0.0, 1.0])[:4] if len(self._v) < 4 else self._v)
    def resized(self, n): return Vector((self._v + [0.0] * n)[:n])
    def resize_2d(self): self._v[:] = self._v[:2]
    def resize_3d(self): self._v[:] = (self._v + [0.0])[:3]
    def resize_4d(self): self._v[:] = self.to_4d()._v
    def to_track_quat(self, track="Z", up="Y"):
        """the rotation that brings the axis `track` into this direction and keeps `up` upwards"""
        neg, ax, u = track[0] == "-", "XYZ".index(track[-1]), "XYZ".index(up[-1])
        if ax == u:
            raise ValueError("Vector.to_track_quat(track, up): can't have the same axis for track and up")
        d = self.normalized() * (-1 if neg else 1)
        c = [None] * 3
        c[ax] = d
        z = Vector((0, 0, 1))
        q = z - d * d.z
        if q.length < 1e-6:
            q = Vector((0, 1, 0)) - d * d.y
        c[u] = q.normalized()
        t = 3 - ax - u
        c[t] = c[ax].cross(c[u]) if (ax + 1) % 3 == u else c[u].cross(c[ax])
        return Matrix((c[0], c[1], c[2])).transposed().to_quaternion()
    def __repr__(self): return "Vector((" + ", ".join(repr(q) for q in self._v) + "))"
    __str__ = lambda self: "<Vector (" + ", ".join(f"{q:.4f}" for q in self._v) + ")>"

class Color(_Seq):
    __slots__ = ()
    def __init__(self, v=(0.0, 0.0, 0.0)):
        self._v, self._cb = [float(q) for q in v], None
    r, g, b = _comp(0), _comp(1), _comp(2)
    @property
    def hsv(self):
        import colorsys
        return colorsys.rgb_to_hsv(*self._v[:3])
    @hsv.setter
    def hsv(self, x):
        import colorsys
        self._v[:3] = colorsys.hsv_to_rgb(*x)
        self._tell()
    h = property(lambda s: s.hsv[0], lambda s, x: setattr(s, "hsv", (x, s.hsv[1], s.hsv[2])))
    s = property(lambda s: s.hsv[1], lambda s, x: setattr(s, "hsv", (s.hsv[0], x, s.hsv[2])))
    v = property(lambda s: s.hsv[2], lambda s, x: setattr(s, "hsv", (s.hsv[0], s.hsv[1], x)))
    def __mul__(self, f): return Color([q * f for q in self._v])
    def __add__(self, o): return Color([a + b for a, b in zip(self._v, o)])
    def from_srgb_to_scene_linear(self): return Color([_lin(q) for q in self._v])
    def from_scene_linear_to_srgb(self): return Color([_srgb(q) for q in self._v])
    def __repr__(self): return "Color((" + ", ".join(repr(q) for q in self._v) + "))"

def _lin(c): return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
def _srgb(c): return c * 12.92 if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055

class Euler(_Seq):
    __slots__ = ("order",)
    def __init__(self, v=(0.0, 0.0, 0.0), order="XYZ"):
        self._v, self._cb, self.order = [float(q) for q in v], None, order
    x, y, z = _comp(0), _comp(1), _comp(2)
    def copy(self): return Euler(self._v, self.order)
    def to_matrix(self):
        m = Matrix.Identity(3)
        for c in self.order:
            m = Matrix.Rotation(self._v["XYZ".index(c)], 3, c) @ m
        return m
    def to_quaternion(self): return self.to_matrix().to_quaternion()
    def rotate_axis(self, ax, a): self._v[:] = (self.to_matrix() @ Matrix.Rotation(a, 3, ax)).to_euler(self.order)._v; self._tell()
    def rotate(self, r): self._v[:] = (_as_mat(r) @ self.to_matrix()).to_euler(self.order)._v; self._tell()
    def make_compatible(self, o): self._v[:] = [a + 2 * math.pi * round((b - a) / (2 * math.pi)) for a, b in zip(self._v, o)]; self._tell()
    def zero(self): self._v[:] = [0.0] * 3; self._tell()
    def __repr__(self): return "Euler((" + ", ".join(repr(q) for q in self._v) + f"), '{self.order}')"

class Quaternion(_Seq):
    __slots__ = ()
    def __init__(self, v=(1.0, 0.0, 0.0, 0.0), angle=None):
        self._cb = None
        if angle is not None:
            a = Vector(v).normalized()
            s = math.sin(angle / 2)
            v = (math.cos(angle / 2), a.x * s, a.y * s, a.z * s)
        self._v = [float(q) for q in v]
        if len(self._v) == 3:                                  # an exponential map
            a = Vector(self._v)
            self._v = Quaternion(a, a.length)._v if a.length else [1.0, 0.0, 0.0, 0.0]
    w, x, y, z = _comp(0), _comp(1), _comp(2), _comp(3)
    def __matmul__(self, o):
        if isinstance(o, Quaternion):
            a, b = self._v, o._v
            return Quaternion((a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3], a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2], a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1], a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]))
        return self.to_matrix() @ (o if isinstance(o, _Seq) else Vector(o))
    def __mul__(self, f): return Quaternion([a * f for a in self._v])
    def __neg__(self): return Quaternion([-a for a in self._v])
    def __add__(self, o): return Quaternion([a + b for a, b in zip(self._v, o)])
    @property
    def magnitude(self): return math.sqrt(sum(a * a for a in self._v))
    def normalized(self):
        m = self.magnitude
        return Quaternion([a / m for a in self._v]) if m else Quaternion()
    def normalize(self): self._v[:] = self.normalized()._v; self._tell()
    def conjugated(self): return Quaternion([self._v[0]] + [-a for a in self._v[1:]])
    def inverted(self):
        m = self.magnitude ** 2
        return Quaternion([a / m for a in self.conjugated()._v])
    def invert(self): self._v[:] = self.inverted()._v; self._tell()
    def dot(self, o): return sum(a * b for a, b in zip(self._v, o))
    def to_matrix(self):
        w, x, y, z = self.normalized()._v
        return Matrix(((1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)), (2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)), (2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y))))
    def to_euler(self, order="XYZ", compat=None): return self.to_matrix().to_euler(order)
    @property
    def angle(self): return 2 * math.acos(max(-1, min(1, self.normalized()._v[0])))
    @property
    def axis(self):
        v = Vector(self._v[1:]).normalized()
        return v if v.length else Vector((1, 0, 0))
    def to_axis_angle(self): return self.axis, self.angle
    def rotation_difference(self, o): return self.inverted() @ o
    def slerp(self, o, f):
        a, b = self.normalized(), o.normalized()
        d = a.dot(b)
        if d < 0:
            b, d = -b, -d
        if d > 0.9995:
            return Quaternion([p + (q - p) * f for p, q in zip(a._v, b._v)]).normalized()
        t = math.acos(d)
        return Quaternion([(p * math.sin((1 - f) * t) + q * math.sin(f * t)) / math.sin(t) for p, q in zip(a._v, b._v)])
    def rotate(self, r): self._v[:] = (_as_mat(r) @ self.to_matrix()).to_quaternion()._v; self._tell()
    def __repr__(self): return "Quaternion((" + ", ".join(repr(q) for q in self._v) + "))"

def _as_mat(r): return r.to_matrix() if isinstance(r, (Euler, Quaternion)) else r.to_3x3()

class Matrix:
    __slots__ = ("_r", "_cb")
    def __init__(self, rows=None):
        self._r = [[float(q) for q in r] for r in rows] if rows is not None else [[float(i == j) for j in range(4)] for i in range(4)]
        self._cb = None
    @classmethod
    def Identity(cls, n): return cls([[float(i == j) for j in range(n)] for i in range(n)])
    @classmethod
    def Translation(cls, v):
        m = cls()
        for i in range(3):
            m._r[i][3] = float(v[i])
        return m
    @classmethod
    def Rotation(cls, a, n, axis="Z"):
        if n == 2:
            return cls(((math.cos(a), -math.sin(a)), (math.sin(a), math.cos(a))))
        if isinstance(axis, str):
            axis = [float(c == axis) for c in "XYZ"]
        x, y, z = Vector(axis).normalized()._v
        c, s = math.cos(a), math.sin(a)
        t = 1 - c
        m = cls(((t * x * x + c, t * x * y - s * z, t * x * z + s * y), (t * x * y + s * z, t * y * y + c, t * y * z - s * x), (t * x * z - s * y, t * y * z + s * x, t * z * z + c)))
        return m.to_4x4() if n == 4 else m
    @classmethod
    def Scale(cls, f, n, axis=None):
        m = cls.Identity(n)
        if axis is None:
            for i in range(min(n, 3)):
                m._r[i][i] = float(f)
        else:
            a = Vector(axis).normalized()
            for i in range(3):
                for j in range(3):
                    m._r[i][j] += (f - 1) * a[i] * a[j]
        return m
    @classmethod
    def Diagonal(cls, v): return cls([[float(v[i]) if i == j else 0.0 for j in range(len(v))] for i in range(len(v))])
    @classmethod
    def LocRotScale(cls, l, r, s):
        m = r.to_matrix().to_4x4() if isinstance(r, (Euler, Quaternion)) else r.to_4x4() if r is not None else cls()
        if s is not None:
            m = m @ cls.Diagonal((s[0], s[1], s[2], 1))
        return cls.Translation(l) @ m if l is not None else m
    @classmethod
    def Shear(cls, plane, n, f):
        m = cls.Identity(n)
        i = "XYZ".index(plane[0]) if plane else 0
        m._r[i][(i + 1) % 3] = float(f if isinstance(f, (int, float)) else f[0])
        return m
    def _tell(self):
        if self._cb:
            self._cb(self)
    def _bind(self, cb):
        self._cb = cb
        return self
    def __len__(self): return len(self._r)
    def __iter__(self): return iter([self[i] for i in range(len(self._r))])
    def __getitem__(self, i):
        if isinstance(i, tuple):
            return self._r[i[0]][i[1]]
        if isinstance(i, slice):
            return [self[k] for k in range(*i.indices(len(self._r)))]
        def put(v):
            self._r[i][:] = v
            self._tell()
        return Vector(self._r[i])._bind(put)
    def __setitem__(self, i, x):
        if isinstance(i, tuple):
            self._r[i[0]][i[1]] = float(x)
        else:
            self._r[i][:] = [float(q) for q in x]
        self._tell()
    def __eq__(self, o): return isinstance(o, Matrix) and len(o) == len(self) and all(abs(a - b) < 1e-6 for p, q in zip(self._r, o._r) for a, b in zip(p, q))
    def __ne__(self, o): return not self == o
    def __hash__(self): return hash(tuple(tuple(r) for r in self._r))
    def copy(self): return Matrix(self._r)
    __copy__ = copy
    def __deepcopy__(self, memo): return self.copy()
    @property
    def row(self): return [self[i] for i in range(len(self._r))]
    @property
    def col(self):
        m = self
        class C:
            def __len__(s): return len(m._r[0])
            def __getitem__(s, j):
                def put(v):
                    for r, q in zip(m._r, v):
                        r[j] = q
                    m._tell()
                return Vector([r[j] for r in m._r])._bind(put)
            def __setitem__(s, j, v):
                for r, q in zip(m._r, v):
                    r[j] = float(q)
                m._tell()
            def __iter__(s): return iter([s[j] for j in range(len(s))])
        return C()
    def __matmul__(self, o):
        if isinstance(o, Matrix):
            t = list(zip(*o._r))
            if len(self._r[0]) != len(o._r):
                raise ValueError("Matrix multiplication: the matrices do not fit")
            return Matrix([[sum(a * b for a, b in zip(r, c)) for c in t] for r in self._r])
        v = list(o)
        n = len(v)
        if n == 3 and len(self._r[0]) == 4:
            v.append(1.0)
        elif n != len(self._r[0]):
            raise ValueError("Matrix multiplication: matrix column count and vector size must match")
        q = [sum(a * b for a, b in zip(r, v)) for r in self._r]
        return Vector(q[:n])
    def __mul__(self, f):
        if isinstance(f, Matrix):
            return Matrix([[a * b for a, b in zip(p, q)] for p, q in zip(self._r, f._r)])
        return Matrix([[a * f for a in r] for r in self._r])
    __rmul__ = __mul__
    def __add__(self, o): return Matrix([[a + b for a, b in zip(p, q)] for p, q in zip(self._r, o._r)])
    def __sub__(self, o): return Matrix([[a - b for a, b in zip(p, q)] for p, q in zip(self._r, o._r)])
    def transposed(self): return Matrix(list(zip(*self._r)))
    def transpose(self): self._r = [list(r) for r in zip(*self._r)]; self._tell()
    def determinant(self):
        a, d = [r[:] for r in self._r], 1.0
        for i in range(len(a)):
            p = max(range(i, len(a)), key=lambda k: abs(a[k][i]))
            if abs(a[p][i]) < 1e-300:
                return 0.0
            if p != i:
                a[i], a[p], d = a[p], a[i], -d
            d *= a[i][i]
            for k in range(i + 1, len(a)):
                f = a[k][i] / a[i][i]
                a[k] = [x - f * y for x, y in zip(a[k], a[i])]
        return d
    def inverted(self, fallback=None):
        n = len(self._r)
        a = [r[:] + [float(i == j) for j in range(n)] for i, r in enumerate(self._r)]
        for i in range(n):
            p = max(range(i, n), key=lambda k: abs(a[k][i]))
            if abs(a[p][i]) < 1e-30:
                if fallback is not None:
                    return Matrix(fallback)
                raise ValueError("Matrix.invert(ed): matrix does not have an inverse")
            a[i], a[p] = a[p], a[i]
            f = a[i][i]
            a[i] = [x / f for x in a[i]]
            for k in range(n):
                if k != i and a[k][i]:
                    f = a[k][i]
                    a[k] = [x - f * y for x, y in zip(a[k], a[i])]
        return Matrix([r[n:] for r in a])
    def inverted_safe(self):
        try:
            return self.inverted()
        except ValueError:
            return Matrix.Identity(len(self._r))
    def invert(self): self._r = self.inverted()._r; self._tell()
    def identity(self): self._r = Matrix.Identity(len(self._r))._r; self._tell()
    def to_3x3(self): return Matrix([r[:3] for r in self._r[:3]])
    def to_2x2(self): return Matrix([r[:2] for r in self._r[:2]])
    def to_4x4(self):
        m = Matrix()
        for i, r in enumerate(self._r[:4]):
            m._r[i][:len(r)] = r
        return m
    def resize_4x4(self): self._r = self.to_4x4()._r
    @property
    def translation(self):
        def put(v):
            for r, q in zip(self._r, v):
                r[3] = q
            self._tell()
        return Vector([r[3] for r in self._r[:3]])._bind(put)
    @translation.setter
    def translation(self, v):
        for r, q in zip(self._r, v):
            r[3] = float(q)
        self._tell()
    def to_translation(self): return Vector([r[3] for r in self._r[:3]])
    def to_scale(self):
        s = [Vector([r[j] for r in self._r[:3]]).length for j in range(3)]
        return Vector([-q for q in s] if self.to_3x3().determinant() < 0 else s)
    @property
    def median_scale(self): return sum(abs(q) for q in self.to_scale()) / 3
    @property
    def is_negative(self): return self.to_3x3().determinant() < 0
    @property
    def is_orthogonal(self): return abs(abs(self.to_3x3().normalized().determinant()) - 1) < 1e-4
    def normalized(self):
        t = [Vector(c).normalized()._v for c in zip(*[r[:3] for r in self._r[:3]])]
        m = self.copy()
        for i in range(3):
            for j in range(3):
                m._r[i][j] = t[j][i]
        return m
    def normalize(self): self._r = self.normalized()._r; self._tell()
    def _pure(self):
        s = self.to_scale()
        return [[self._r[i][j] / (s[j] or 1) for j in range(3)] for i in range(3)]
    def to_quaternion(self):
        m = self._pure()
        t = m[0][0] + m[1][1] + m[2][2]
        if t > 0:
            s = math.sqrt(t + 1) * 2
            q = (s / 4, (m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s)
        else:
            i = max(range(3), key=lambda k: m[k][k])
            j, k = (i + 1) % 3, (i + 2) % 3
            s = math.sqrt(max(m[i][i] - m[j][j] - m[k][k] + 1, 1e-30)) * 2
            q = [(m[k][j] - m[j][k]) / s, 0, 0, 0]
            q[1 + i], q[1 + j], q[1 + k] = s / 4, (m[j][i] + m[i][j]) / s, (m[k][i] + m[i][k]) / s
        return Quaternion(q).normalized()
    def to_euler(self, order="XYZ", compat=None):
        m = self._pure()
        i, j, k = ("XYZ".index(c) for c in order)
        odd = (i + 1) % 3 != j
        c = math.hypot(m[i][i], m[j][i])
        e = [0.0] * 3
        if c > 1e-6:
            e[i], e[j], e[k] = math.atan2(m[k][j], m[k][k]), math.atan2(-m[k][i], c), math.atan2(m[j][i], m[i][i])
        else:
            e[i], e[j] = math.atan2(-m[j][k], m[j][j]), math.atan2(-m[k][i], c)
        return Euler([-q for q in e] if odd else e, order)
    def decompose(self): return self.to_translation(), self.to_quaternion(), self.to_scale()
    def __repr__(self): return "Matrix((" + ",\n        ".join("(" + ", ".join(repr(q) for q in r) + ")" for r in self._r) + "))"

mathutils = types.ModuleType("mathutils")
mathutils.__dict__.update(Vector=Vector, Matrix=Matrix, Quaternion=Quaternion, Euler=Euler, Color=Color)
geometry, noise_, kdtree, bvhtree, interpolate = (types.ModuleType("mathutils." + n) for n in ("geometry", "noise", "kdtree", "bvhtree", "interpolate"))
mathutils.__dict__.update(geometry=geometry, noise=noise_, kdtree=kdtree, bvhtree=bvhtree, interpolate=interpolate)

def _line_plane(a, b, co, no, no_flip=False):
    a, d = Vector(a), Vector(b) - Vector(a)
    k = d.dot(no)
    return None if abs(k) < 1e-12 else a + d * ((Vector(co) - a).dot(no) / k)
def _line_line(a, b, c, d):
    a, c = Vector(a).to_3d(), Vector(c).to_3d()
    u, v, w = Vector(b).to_3d() - a, Vector(d).to_3d() - c, a - c
    A, B, C, D, E = u.dot(u), u.dot(v), v.dot(v), u.dot(w), v.dot(w)
    k = A * C - B * B
    return None if abs(k) < 1e-12 else (a + u * ((B * E - C * D) / k), c + v * ((A * E - B * D) / k))
def _line_line_2d(a, b, c, d):
    r, s, q = (b[0] - a[0], b[1] - a[1]), (d[0] - c[0], d[1] - c[1]), (c[0] - a[0], c[1] - a[1])
    k = r[0] * s[1] - r[1] * s[0]
    if abs(k) < 1e-12:
        return None
    t, u = (q[0] * s[1] - q[1] * s[0]) / k, (q[0] * r[1] - q[1] * r[0]) / k
    return Vector((a[0] + t * r[0], a[1] + t * r[1])) if 0 <= t <= 1 and 0 <= u <= 1 else None
def _point_line(p, a, b):
    a = Vector(a)
    d = Vector(b) - a
    t = (Vector(p) - a).dot(d) / max(d.length_squared, 1e-30)
    return a + d * t, t
def _bezier(a, ha, hb, b, n):
    a, ha, hb, b = map(Vector, (a, ha, hb, b))
    return [a * (1 - t) ** 3 + ha * (3 * t * (1 - t) ** 2) + hb * (3 * t * t * (1 - t)) + b * t ** 3 for t in (i / (n - 1) for i in range(n))]
def _newell(p):
    n = [0.0, 0.0, 0.0]
    for a, b in zip(p, p[1:] + p[:1]):
        n[0] += (a[1] - b[1]) * (a[2] + b[2])
        n[1] += (a[2] - b[2]) * (a[0] + b[0])
        n[2] += (a[0] - b[0]) * (a[1] + b[1])
    return n
def _ray_tri(a, b, c, d, o, clip=True):
    a, b, c, d, o = map(Vector, (a, b, c, d, o))
    e, f = b - a, c - a
    p = d.cross(f)
    k = e.dot(p)
    if abs(k) < 1e-14:
        return None
    s = o - a
    u, q = s.dot(p) / k, s.cross(e)
    v, t = d.dot(q) / k, f.dot(q) / k
    return o + d * t if t >= 0 and (not clip or (u >= 0 and v >= 0 and u + v <= 1)) else None
geometry.__dict__.update(intersect_line_plane=_line_plane, intersect_line_line=_line_line, intersect_line_line_2d=_line_line_2d, intersect_point_line=_point_line, interpolate_bezier=_bezier, intersect_ray_tri=_ray_tri,
    normal=lambda *p: Vector(_newell([list(q) for q in (p[0] if len(p) == 1 else p)])).normalized(), area_tri=lambda a, b, c: (Vector(b) - Vector(a)).cross(Vector(c) - Vector(a)).length / 2, distance_point_to_plane=lambda p, c, n: (Vector(p) - Vector(c)).dot(Vector(n).normalized()))

_P = list(range(256))
random.Random(7).shuffle(_P)
_P *= 2
def _noise(p, noise_basis="PERLIN_ORIGINAL"):
    x, y, z = (float(q) for q in p)
    X, Y, Z = math.floor(x), math.floor(y), math.floor(z)
    x, y, z = x - X, y - Y, z - Z
    X, Y, Z = X & 255, Y & 255, Z & 255
    f = lambda t: t * t * t * (t * (t * 6 - 15) + 10)
    def g(i, j, k):
        h = _P[_P[_P[X + i] + Y + j] + Z + k] & 15
        a, b, c = x - i, y - j, z - k
        u, v = (a if h < 8 else b), (b if h < 4 else a if h in (12, 14) else c)
        return (-u if h & 1 else u) + (-v if h & 2 else v)
    m = lambda a, b, t: a + (b - a) * t
    u, v, w = f(x), f(y), f(z)
    return m(m(m(g(0, 0, 0), g(1, 0, 0), u), m(g(0, 1, 0), g(1, 1, 0), u), v), m(m(g(0, 0, 1), g(1, 0, 1), u), m(g(0, 1, 1), g(1, 1, 1), u), v), w)
def _fractal(p, H, lac, octaves, noise_basis=None):
    s, a, p = 0.0, 1.0, Vector(p)
    for _ in range(int(octaves)):
        s += _noise(p) * a
        a *= lac ** -H
        p = p * lac
    return s
def _turb(p, octaves, hard, noise_basis=None, amplitude_scale=0.5, frequency_scale=2.0):
    s, a, p = 0.0, 1.0, Vector(p)
    for _ in range(int(octaves)):
        n = _noise(p)
        s += (abs(n) if hard else n) * a
        a, p = a * amplitude_scale, p * frequency_scale
    return s
noise_.__dict__.update(noise=_noise, fractal=_fractal, turbulence=_turb, noise_vector=lambda p, noise_basis=None: Vector((_noise(Vector(p) + Vector((13.5, 13.5, 13.5))), _noise(p), _noise(Vector(p) - Vector((13.5, 13.5, 13.5))))), random=random.random, seed_set=random.seed, cell=lambda p: random.Random(hash(tuple(math.floor(q) for q in p))).random(),
    random_unit_vector=lambda size=3: Vector([random.gauss(0, 1) for _ in range(size)]).normalized(), random_vector=lambda size=3: Vector([random.uniform(-1, 1) for _ in range(size)]))
class KDTree:
    def __init__(self, size=0): self.p = []
    def insert(self, co, index): self.p.append((Vector(co), index))
    def balance(self): pass
    def find_n(self, co, n):
        co = Vector(co)
        return [(p, i, d) for d, i, p in sorted(((p - co).length, i, p) for p, i in self.p)[:n]] if False else sorted(((p, i, (p - co).length) for p, i in self.p), key=lambda q: q[2])[:n]
    def find(self, co, filter=None):
        r = [q for q in self.find_n(co, len(self.p)) if filter is None or filter(q[1])]
        return r[0] if r else (None, None, None)
    def find_range(self, co, radius): return [q for q in self.find_n(co, len(self.p)) if q[2] <= radius]
kdtree.KDTree = KDTree
class BVHTree:
    def __init__(self, tris): self.t = tris
    @classmethod
    def FromPolygons(cls, v, f, all_triangles=False, epsilon=0.0): return cls([(Vector(v[p[0]]), Vector(v[p[k]]), Vector(v[p[k + 1]]), i) for i, p in enumerate(f) for k in range(1, len(p) - 1)])
    @classmethod
    def FromObject(cls, o, dg=None, deform=True, cage=False, epsilon=0.0):
        m = o.evaluated_get(dg).to_mesh()
        return cls.FromPolygons([v.co for v in m.vertices], [list(p.vertices) for p in m.polygons])
    @classmethod
    def FromBMesh(cls, bm, epsilon=0.0):
        bm.verts.index_update()
        return cls.FromPolygons([v.co for v in bm.verts], [[v.index for v in f.verts] for f in bm.faces])
    def ray_cast(self, o, d, distance=1e30):
        best, o, d = (None, None, None, None), Vector(o), Vector(d).normalized()
        for a, b, c, i in self.t:
            p = _ray_tri(a, b, c, d, o)
            if p and (p - o).length < distance:
                distance = (p - o).length
                best = (p, (b - a).cross(c - a).normalized(), i, distance)
        return best
    def find_nearest(self, co, distance=1e30):
        best, co = (None, None, None, None), Vector(co)
        for a, b, c, i in self.t:
            ab, ac, ap = b - a, c - a, co - a
            n = ab.cross(ac)
            k = n.length_squared
            q = co - n * (ap.dot(n) / k) if k else a
            u, v = (ab.cross(q - a).dot(n) / k, (q - a).cross(ac).dot(n) / k) if k else (0, 0)
            if u < 0 or v < 0 or u + v > 1:
                q = min((s + (e - s) * max(0, min(1, (co - s).dot(e - s) / max((e - s).length_squared, 1e-30))) for s, e in ((a, b), (b, c), (c, a))), key=lambda p: (p - co).length)
            if (q - co).length < distance:
                distance = (q - co).length
                best = (q, n.normalized(), i, distance)
        return best
bvhtree.BVHTree = BVHTree

# ── the scene as it was fetched, and what has changed since ───────────
KINDS = ("objects", "data", "materials", "images", "collections")
O_OBJ, O_DATA, O_MAT, O_WORLD, O_SCENE = range(5)
class State:
    def __init__(self):
        self.raw, self.ix, self.dirty, self.dead, self.top, self.stale = None, {}, set(), {k: [] for k in KINDS}, set(), False
        self.mesh, self.mode, self.defs, self.objs = {}, "OBJECT", None, {}
        self.local = {}                                         # python-only things for (kind, id)
    def pull(self):
        self.raw = link.call("pull")
        self.ix = {k: {q["id"]: q for q in self.raw[k]} for k in KINDS}
        self.dirty.clear(), self.top.clear()
        self.dead = {k: [] for k in KINDS}
        self.stale = False
        for i, m in list(self.mesh.items()):
            d = self.ix["data"].get(i)
            if not d or (m.gen != d["mesh_gen"] and m.gen != -1):
                del self.mesh[i]
            else:
                m.gen = d["mesh_gen"]
    def touch(self, kind, i):
        self.dirty.add((kind, i))
        self.stale = True
    def touch_top(self, k):
        self.top.add(k)
        self.stale = True
    def fresh(self):
        self.raw["next"] += 1
        return self.raw["next"]
    def flush(self):
        if not (self.dirty or self.top or any(self.dead.values())):
            return
        a = {"next": self.raw["next"]}
        for k in KINDS:
            r = []
            for kind, i in sorted(self.dirty, key=lambda q: q[1]):
                q = self.ix[k].get(i) if kind == k else None
                if q is None:
                    continue
                q = {n: v for n, v in q.items() if n not in ("world", "bounds", "mesh_gen", "counts")}
                m = self.mesh.get(i) if k == "data" else None
                if m is not None and m.changed:
                    q["mesh"] = m.dump()
                    m.changed, m.gen = False, -1
                r.append(q)
            if r:
                a[k] = r
        if any(self.dead.values()):
            a["delete"] = {k: v for k, v in self.dead.items() if v}
        for k in ("active", "camera", "coll", "cursor", "name", "extra"):
            if k in self.top and k in self.raw:
                a[k] = self.raw[k]
        for k in ("set", "world", "fcurves"):
            if k in self.top:
                a[k] = self.raw[k]
        self.dirty.clear(), self.top.clear()
        self.dead = {k: [] for k in KINDS}
        link.call("apply", a)
        for q in self.raw["images"]:
            q.pop("file", None)
        self.stale = True
    def sync(self):
        if self.stale:
            self.flush()
            self.pull()
    def op(self, op_, **a):
        self.flush()
        try:
            return link.call(op_, a)
        finally:
            self.pull()
S = State()

class Geo:
    """a mesh in flat arrays"""
    def __init__(self, j=None):
        self.gen, self.changed = -1, False
        g = lambda k, t: array.array(t, base64.b64decode(j.get(k) or "")) if j else array.array(t)
        self.co, self.fo, self.c, self.fm, self.e, self.ec = g("v", "d"), g("fo", "i"), g("c", "i"), g("fm", "h"), g("e", "i"), g("ec", "f")
        self.vf, self.ff, self.ef = (bytearray(base64.b64decode(j.get(k) or "")) if j else bytearray() for k in ("vf", "ff", "ef"))
        self.uv = g("uv", "d") if j and "uv" in j else None
        self.col = g("col", "f") if j and "col" in j else None
        if not self.fo:
            self.fo.append(0)
        self._eix = None
    def dump(self):
        self.fo[-1] = len(self.c)
        j = {k: b64(getattr(self, a).tobytes()) for k, a in (("v", "co"), ("fo", "fo"), ("c", "c"), ("fm", "fm"), ("e", "e"), ("ec", "ec"))}
        j.update(vf=b64(bytes(self.vf)), ff=b64(bytes(self.ff)), ef=b64(bytes(self.ef)))
        if self.uv is not None:
            j["uv"] = b64(self.uv.tobytes())
        if self.col is not None:
            j["col"] = b64(self.col.tobytes())
        return j
    nv = property(lambda s: len(s.co) // 3)
    nf = property(lambda s: len(s.fo) - 1)
    ne = property(lambda s: len(s.e) // 2)
    def face(self, f): return self.c[self.fo[f]:self.fo[f + 1]].tolist()
    def pt(self, i): return self.co[i * 3:i * 3 + 3].tolist()
    def add_vert(self, p, f=0):
        self.co.extend((float(p[0]), float(p[1]), float(p[2])))
        self.vf.append(f)
        return self.nv - 1
    def add_face(self, v, mat=0, f=0):
        self.c.extend(v)
        self.fo.append(len(self.c))
        self.fm.append(mat)
        self.ff.append(f)
        if self.uv is not None:
            self.uv.extend([0.0] * (2 * len(v)))
        if self.col is not None:
            self.col.extend([1.0] * (4 * len(v)))
    def link(self):
        """edges out of the faces; what the old ones carried stays"""
        old = {}
        for i in range(self.ne):
            a, b = self.e[i * 2], self.e[i * 2 + 1]
            old[(a, b) if a < b else (b, a)] = (self.ef[i], self.ec[i])
        out = {}
        for f in range(self.nf):
            v = self.face(f)
            for a, b in zip(v, v[1:] + v[:1]):
                k = (a, b) if a < b else (b, a)
                if k not in out:
                    q = old.get(k, (0, 0.0))
                    out[k] = (q[0] & ~16, q[1])
        for k, q in old.items():
            if k not in out:
                out[k] = (q[0] | 16, q[1])
        self.e, self.ef, self.ec = array.array("i", [x for k in out for x in k]), bytearray(q[0] for q in out.values()), array.array("f", [q[1] for q in out.values()])
        self._eix = None
    def eindex(self):
        if self._eix is None or len(self._eix) != self.ne:
            self._eix = {tuple(sorted(self.e[i * 2:i * 2 + 2])): i for i in range(self.ne)}
        return self._eix
    def normals(self):
        n = [[0.0, 0.0, 0.0] for _ in range(self.nv)]
        for f in range(self.nf):
            v = self.face(f)
            q = _newell([self.pt(i) for i in v])
            for i in v:
                n[i] = [a + b for a, b in zip(n[i], q)]
        return n
    def set(self, o):
        for k in ("co", "fo", "c", "fm", "e", "ec", "vf", "ff", "ef", "uv", "col"):
            v = getattr(o, k)
            setattr(self, k, v[:] if v is not None else None)
        self._eix = None

# ── what all of Blender's things have in common ───────────────────────
class Bl:
    """attributes that are not known are kept, with a note that they do nothing"""
    _quiet = frozenset()
    def __setattr__(self, n, x):
        if n[0] == "_" or hasattr(type(self), n):
            object.__setattr__(self, n, x)
            return
        if n not in self._quiet and n not in self._dead:
            note(f"{type(self).__name__}.{n} has no effect here")
        self._keep()[n] = x
    _dead = {}
    def _keep(self): return self.__dict__.setdefault("_x", {})
    def __getattr__(self, n):
        if n[:2] != "__":
            k = self._keep()
            if n in k:
                return k[n]
            if n in type(self)._dead:
                v = type(self)._dead[n]
                return v() if callable(v) else v
        raise AttributeError(f"'{type(self).__name__}' object has no attribute '{n}'")
    @property
    def bl_rna(self):
        t = type(self)
        ps = [types.SimpleNamespace(identifier=n, name=n, description="", type="") for n in dir(t) if n[0] != "_" and isinstance(getattr(t, n, None), property)]
        return types.SimpleNamespace(identifier=t.__name__, name=t.__name__, description=(t.__doc__ or "").strip(), properties=PropList(ps))
    rna_type = bl_rna
    def path_from_id(self, prop=""): return prop
    def as_pointer(self): return id(self)
    def property_unset(self, n): pass
    def is_property_set(self, n, **k): return True

class PropList(list):
    def __getitem__(self, i): return next(q for q in self if q.identifier == i) if isinstance(i, str) else list.__getitem__(self, i)
    def keys(self): return [q.identifier for q in self]
    def get(self, n, d=None): return next((q for q in self if q.identifier == n), d)
    def __contains__(self, n): return any(q.identifier == n for q in self) if isinstance(n, str) else list.__contains__(self, n)

def num(key, integer=False, lo=None, hi=None):
    def g(s): return s._d[key]
    def p(s, x):
        if isinstance(x, (str, list, tuple, dict)) or x is None:
            raise TypeError(f"{type(s).__name__}.{key}: expected a {'int' if integer else 'float'} type, not {type(x).__name__}")
        x = int(x) if integer else float(x)
        s._d[key] = x if lo is None else min(max(x, lo), hi if hi is not None else x)
        s._touch()
    return property(g, p)
def flag(key, inv=False):
    return property(lambda s: bool(s._d[key]) != inv, lambda s, x: (s._d.__setitem__(key, int(bool(x) != inv)), s._touch())[0])
def vec(key, cls=Vector, n=None):
    def g(s):
        def cb(v):
            s._d[key] = list(v)
            s._touch()
        return cls(s._d[key])._bind(cb)
    def p(s, x):
        old = s._d[key]
        x = [float(x)] * len(old) if isinstance(x, (int, float)) else [float(q) for q in x]
        if len(x) != len(old):
            if len(x) == 3 and len(old) == 4 and cls is Color:
                x.append(old[3])
            else:
                raise ValueError(f"bpy_struct: {type(s).__name__}.{key}: sequences of dimension 0 should contain {len(old)} items, not {len(x)}")
        s._d[key] = x
        s._touch()
    return property(g, p)
def enum(key, items):
    def g(s): return items[min(max(int(s._d[key]), 0), len(items) - 1)]
    def p(s, x):
        if x not in items:
            raise TypeError(f'bpy_struct: item.attr = val: enum "{x}" not found in ({", ".join(repr(i) for i in items)})')
        s._d[key] = items.index(x)
        s._touch()
    return property(g, p)

class ID(Bl):
    """a datablock: a number that is looked up in the fetched scene"""
    _kind = None
    def __init__(self, i): self.__dict__["_id"] = i
    @property
    def _d(self):
        try:
            return S.ix[self._kind][self._id]
        except KeyError:
            raise ReferenceError(f"StructRNA of type {type(self).__name__} has been removed") from None
    def _keep(self): return S.local.setdefault((self._kind, self._id), {})
    def _touch(self): S.touch(self._kind, self._id)
    def __eq__(self, o): return isinstance(o, ID) and o._kind == self._kind and o._id == self._id
    def __ne__(self, o): return not self == o
    def __hash__(self): return hash((self._kind, self._id))
    def _others(self): return [q["name"] for q in S.raw[self._kind] if q["id"] != self._id]
    @property
    def name(self): return self._d["name"]
    @name.setter
    def name(self, x):
        self._d["name"] = _unique(str(x), set(self._others()))
        self._touch()
    @property
    def name_full(self): return self.name
    def __repr__(self): return f"bpy.data.{self._where}['{self.name}']"
    _where = "objects"
    @property
    def id_type(self): return type(self).__name__.upper()
    library = override_library = asset_data = None
    is_library_indirect = is_missing = is_evaluated = False
    use_fake_user = property(lambda s: s._keep().get("fake", False), lambda s, x: s._keep().__setitem__("fake", bool(x)))
    use_extra_user = tag = property(lambda s: False, lambda s, x: None)
    preview = None
    def preview_ensure(self): return None
    def user_clear(self): pass
    def update_tag(self, refresh=None): pass
    def asset_mark(self): note("assets are not supported")
    @property
    def original(self): return self
    @property
    def users(self): return 1
    # custom properties
    def _props(self): return self._d.setdefault("extra", {}).setdefault("props", {})
    def __getitem__(self, k): return self._props()[k]
    def __setitem__(self, k, x):
        if hasattr(x, "tolist"):
            x = x.tolist()
        self._props()[k] = list(x) if isinstance(x, (tuple, _Seq)) else x
        self._touch()
    def __delitem__(self, k): del self._props()[k]; self._touch()
    def __contains__(self, k): return k in self._d.get("extra", {}).get("props", {})
    def get(self, k, d=None): return self._d.get("extra", {}).get("props", {}).get(k, d)
    def keys(self): return self._d.get("extra", {}).get("props", {}).keys()
    def items(self): return self._d.get("extra", {}).get("props", {}).items()
    def id_properties_ensure(self): return self._props()
    def id_properties_ui(self, k): return types.SimpleNamespace(update=lambda **a: None)
    # animation
    _own = None
    def _anim(self): return (self._own, self._id)
    def keyframe_insert(self, data_path, index=-1, frame=None, group="", options=set(), keytype="KEYFRAME"): return _key(self, *self._anim(), data_path, index, frame)
    def keyframe_delete(self, data_path, index=-1, frame=None, group=""): return _unkey(*self._anim(), data_path, index, frame)
    def driver_add(self, *a): raise RuntimeError("b3D does not support drivers; use keyframes")
    def animation_data_create(self): return AnimData(self)
    def animation_data_clear(self): AnimData(self).drop()
    @property
    def animation_data(self):
        a = AnimData(self)
        return a if a.curves() or self._keep().get("anim") else None

def _unique(name, taken):
    name = name[:63] or "Untitled"
    if name not in taken:
        return name
    base = re.sub(r"\.\d{3}$", "", name)
    return next(n for n in (f"{base[:58]}.{i:03d}" for i in itertools.count(1)) if n not in taken)

class Coll(Bl):
    """a list that is also found by name"""
    def __init__(self, items): self.__dict__["_f"] = items
    def _l(self): return self._f()
    def __len__(self): return len(self._l())
    def __iter__(self): return iter(self._l())
    def __bool__(self): return len(self) > 0
    def __getitem__(self, k):
        l = self._l()
        if isinstance(k, str):
            for q in l:
                if q.name == k:
                    return q
            raise KeyError(f'bpy_prop_collection[key]: key "{k}" not found')
        if isinstance(k, slice):
            return l[k]
        try:
            return l[k]
        except IndexError:
            raise IndexError(f"bpy_prop_collection[index]: index {k} out of range, size {len(l)}") from None
    def get(self, k, d=None): return next((q for q in self._l() if q.name == k), d)
    def find(self, k): return next((i for i, q in enumerate(self._l()) if q.name == k), -1)
    def keys(self): return [q.name for q in self._l()]
    def values(self): return self._l()
    def items(self): return [(q.name, q) for q in self._l()]
    def __contains__(self, k): return any(q.name == k for q in self._l()) if isinstance(k, str) else any(q == k for q in self._l())
    def __add__(self, o): return list(self) + list(o)
    def foreach_get(self, n, out):
        k = 0
        for q in self._l():
            v = getattr(q, n)
            for x in (v if hasattr(v, "__len__") and not isinstance(v, str) else (v,)):
                out[k] = x
                k += 1
    def foreach_set(self, n, x):
        x = _flat(x)
        l = self._l()
        k = len(x) // len(l) if l else 0
        for i, q in enumerate(l):
            setattr(q, n, x[i] if k == 1 else x[i * k:i * k + k])
    def __repr__(self): return f"<bpy_collection[{len(self)}]>"
    def update(self): pass

def _flat(x):
    if hasattr(x, "ravel"):
        return x.ravel().tolist()
    return list(x)

# ── meshes ────────────────────────────────────────────────────────────
class Elem(Bl):
    __slots__ = ("_m", "index")
    def __init__(self, m, i):
        object.__setattr__(self, "_m", m)
        object.__setattr__(self, "index", i)
    def __eq__(self, o): return type(o) is type(self) and o.index == self.index and o._m == self._m
    def __hash__(self): return hash((type(self), self.index))
    _x = property(lambda s: {})
    def _keep(self): return {}
def bit(arr, b):
    def p(s, x):
        a = getattr(s._m._g, arr)
        a[s.index] = a[s.index] | b if x else a[s.index] & ~b
        s._m._chg()
    return property(lambda s: bool(getattr(s._m._g, arr)[s.index] & b), p)

class MeshVertex(Elem):
    __slots__ = ()
    @property
    def co(self):
        def cb(v):
            self._m._g.co[self.index * 3:self.index * 3 + 3] = array.array("d", v)
            self._m._chg()
        return Vector(self._m._g.pt(self.index))._bind(cb)
    @co.setter
    def co(self, v):
        self._m._g.co[self.index * 3:self.index * 3 + 3] = array.array("d", [float(q) for q in v])
        self._m._chg()
    undeformed_co = co
    normal = property(lambda s: Vector(s._m._normals()[s.index]).normalized())
    select, hide = bit("vf", 1), bit("vf", 4)
    groups = property(lambda s: [])
class MeshEdge(Elem):
    __slots__ = ()
    def _pv(self, x):
        self._m._g.e[self.index * 2:self.index * 2 + 2] = array.array("i", [int(q) for q in x])
        self._m._chg()
    vertices = property(lambda s: s._m._g.e[s.index * 2:s.index * 2 + 2].tolist(), _pv)
    key = property(lambda s: tuple(sorted(s.vertices)))
    select, use_edge_sharp, use_seam, is_loose = bit("ef", 1), bit("ef", 2), bit("ef", 8), bit("ef", 16)
    hide = property(lambda s: False, lambda s, x: None)
    def _pc(self, x): self._m._g.ec[self.index] = float(x); self._m._chg()
    crease = property(lambda s: s._m._g.ec[s.index], _pc)
class MeshLoop(Elem):
    __slots__ = ()
    def _pv(self, x): self._m._g.c[self.index] = int(x); self._m._chg()
    vertex_index = property(lambda s: s._m._g.c[s.index], _pv)
    @property
    def _poly(self):
        import bisect
        return MeshPolygon(self._m, bisect.bisect_right(self._m._g.fo, self.index) - 1)
    @property
    def edge_index(self):
        p, g = self._poly, self._m._g
        k = self.index + 1 if self.index + 1 < g.fo[p.index + 1] else g.fo[p.index]
        return g.eindex()[tuple(sorted((g.c[self.index], g.c[k])))]
    normal = property(lambda s: s._m.vertices[s.vertex_index].normal if s._poly.use_smooth else s._poly.normal)
class MeshPolygon(Elem):
    __slots__ = ()
    vertices = property(lambda s: s._m._g.face(s.index))
    loop_start = property(lambda s: s._m._g.fo[s.index], lambda s, x: s._m._g.fo.__setitem__(s.index, int(x)))
    loop_total = property(lambda s: s._m._g.fo[s.index + 1] - s._m._g.fo[s.index], lambda s, x: None)
    loop_indices = property(lambda s: range(s._m._g.fo[s.index], s._m._g.fo[s.index + 1]))
    def _pts(self): return [self._m._g.pt(i) for i in self.vertices]
    normal = property(lambda s: Vector(_newell(s._pts())).normalized())
    area = property(lambda s: Vector(_newell(s._pts())).length / 2)
    @property
    def center(self):
        p = self._pts()
        return Vector([sum(q[k] for q in p) / len(p) for k in range(3)])
    def _pm(self, x): self._m._g.fm[self.index] = int(x); self._m._chg()
    material_index = property(lambda s: s._m._g.fm[s.index], _pm)
    use_smooth, select, hide = bit("ff", 2), bit("ff", 1), bit("ff", 4)
    edge_keys = property(lambda s: [tuple(sorted(q)) for q in zip(s.vertices, s.vertices[1:] + s.vertices[:1])])
    def flip(self):
        g, a, b = self._m._g, self.loop_start, self.loop_start + self.loop_total
        g.c[a:b] = g.c[a:b][::-1]
        for arr, n in ((g.uv, 2), (g.col, 4)):
            if arr is not None:
                q = [arr[i * n:i * n + n] for i in range(a, b)][::-1]
                arr[a * n:b * n] = array.array(arr.typecode, [x for y in q for x in y])
        self._m._chg()

class MeshList(Coll):
    """vertices, edges, loops, polygons: whole columns at once where that is possible"""
    def __init__(self, m, cls): self.__dict__.update(_m=m, _c=cls)
    def __len__(self):
        g = self._m._g
        return {MeshVertex: g.nv, MeshEdge: g.ne, MeshLoop: len(g.c), MeshPolygon: g.nf}[self._c]
    def _l(self): return [self._c(self._m, i) for i in range(len(self))]
    def __getitem__(self, i):
        if isinstance(i, slice):
            return self._l()[i]
        n = len(self)
        if i < -n or i >= n:
            raise IndexError(f"bpy_prop_collection[index]: index {i} out of range, size {n}")
        return self._c(self._m, i % n)
    def __contains__(self, q): return isinstance(q, self._c)
    _fast = {(MeshVertex, "co"): "co", (MeshLoop, "vertex_index"): "c", (MeshPolygon, "material_index"): "fm", (MeshEdge, "vertices"): "e", (MeshPolygon, "vertices"): "c"}
    def foreach_get(self, n, out):
        a = self._fast.get((self._c, n))
        if a:
            out[:] = getattr(self._m._g, a).tolist() if hasattr(out, "dtype") or isinstance(out, list) else array.array(out.typecode, getattr(self._m._g, a).tolist())
        elif (self._c, n) == (MeshPolygon, "loop_start"):
            out[:] = self._m._g.fo[:-1].tolist() if not isinstance(out, array.array) else array.array(out.typecode, self._m._g.fo[:-1].tolist())
        else:
            Coll.foreach_get(self, n, out)
    def foreach_set(self, n, x):
        g, a = self._m._g, self._fast.get((self._c, n))
        x = _flat(x)
        if a:
            old = getattr(g, a)
            if len(x) != len(old):
                raise TypeError(f"foreach_set: couldn't access a sequence of {len(x)} items; {len(old)} needed")
            setattr(g, a, array.array(old.typecode, [float(q) for q in x] if old.typecode in "df" else [int(q) for q in x]))
        elif (self._c, n) == (MeshPolygon, "loop_start"):
            g.fo[:-1] = array.array("i", [int(q) for q in x])
            g.fo[-1] = len(g.c)
        elif (self._c, n) == (MeshPolygon, "loop_total"):
            pass
        else:
            Coll.foreach_set(self, n, x)
        self._m._chg()
    def add(self, n):
        g = self._m._g
        if self._c is MeshVertex:
            g.co.extend([0.0] * (3 * n)); g.vf.extend(bytes(n))
        elif self._c is MeshEdge:
            g.e.extend([0] * (2 * n)); g.ef.extend(bytes(n)); g.ec.extend([0.0] * n)
        elif self._c is MeshLoop:
            g.c.extend([0] * n)
            if g.uv is not None:
                g.uv.extend([0.0] * (2 * n))
            if g.col is not None:
                g.col.extend([1.0] * (4 * n))
        else:
            g.fo.extend([len(g.c)] * n); g.fm.extend([0] * n); g.ff.extend(bytes(n))
        self._m._chg()
    active = None

class UVLoop(Elem):
    __slots__ = ()
    def _p(self, v):
        self._m._g.uv[self.index * 2:self.index * 2 + 2] = array.array("d", [float(v[0]), float(v[1])])
        self._m._chg()
    uv = property(lambda s: Vector(s._m._g.uv[s.index * 2:s.index * 2 + 2])._bind(s._p), _p)
    vector = uv
    select = pin_uv = property(lambda s: False, lambda s, x: None)
class ColLoop(Elem):
    __slots__ = ()
    def _p(self, v):
        v = [float(q) for q in v]
        self._m._g.col[self.index * 4:self.index * 4 + 4] = array.array("f", (v + [1.0])[:4])
        self._m._chg()
    color = property(lambda s: Vector(s._m._g.col[s.index * 4:s.index * 4 + 4])._bind(s._p), _p)
    vector = color
    color_srgb = property(lambda s: Vector([_srgb(q) for q in s.color[:3]] + [s.color[3]]), lambda s, v: s._p([_lin(q) for q in v[:3]] + list(v[3:])))
class LayerData(Coll):
    def __init__(self, m, cls, arr, n): self.__dict__.update(_m=m, _c=cls, _a=arr, _n=n)
    def __len__(self): return len(getattr(self._m._g, self._a) or ()) // self._n
    def _l(self): return [self._c(self._m, i) for i in range(len(self))]
    def __getitem__(self, i): return self._l()[i] if isinstance(i, slice) else self._c(self._m, i % len(self))
    def foreach_get(self, n, out): out[:] = getattr(self._m._g, self._a).tolist() if not isinstance(out, array.array) else array.array(out.typecode, getattr(self._m._g, self._a).tolist())
    def foreach_set(self, n, x):
        a, x = getattr(self._m._g, self._a), _flat(x)
        if len(x) != len(a):
            raise TypeError(f"foreach_set: {len(a)} numbers needed, not {len(x)}")
        a[:] = array.array(a.typecode, [float(q) for q in x])
        self._m._chg()
class Layer(Bl):
    _quiet = frozenset(("name", "active_render", "active", "active_clone"))
    def __init__(self, m, name, cls, arr, n):
        self.__dict__.update(_m=m, _x={"name": name, "active": True, "active_render": True}, data=LayerData(m, cls, arr, n))
    domain, data_type = "CORNER", "FLOAT_COLOR"
    uv = property(lambda s: s.data)
class LayerList(Coll):
    """one set of coordinates, one set of colours: more are not kept"""
    def __init__(self, m, what): self.__dict__.update(_m=m, _w=what)
    def _l(self):
        g = self._m._g
        a = self._w[0]
        if getattr(g, a) is None:
            return []
        k = self._m._keep()
        if a not in k:
            k[a] = Layer(self._m, self._w[1], self._w[2], a, self._w[3])
        return [k[a]]
    def new(self, name=None, type="FLOAT_COLOR", domain="CORNER", do_init=True):
        g = self._m._g
        if getattr(g, self._w[0]) is not None:
            note(f"a mesh has one {self._w[1]} layer here; '{name}' is the same one")
        else:
            setattr(g, self._w[0], array.array("d" if self._w[3] == 2 else "f", [0.0 if self._w[3] == 2 else 1.0] * (self._w[3] * len(g.c))))
            if self._w[3] == 2:
                for f in range(g.nf):
                    n = g.fo[f + 1] - g.fo[f]
                    for i in range(n):
                        uv = ((0, 0), (1, 0), (1, 1), (0, 1))[i] if n == 4 else (0.5 + 0.5 * math.cos(2 * math.pi * i / n), 0.5 + 0.5 * math.sin(2 * math.pi * i / n))
                        g.uv[(g.fo[f] + i) * 2:(g.fo[f] + i) * 2 + 2] = array.array("d", uv)
        if domain == "POINT":
            note("colours are kept per face corner")
        self._m._chg()
        l = self._l()[0]
        if name:
            l.name = name
        return l
    def remove(self, l): setattr(self._m._g, self._w[0], None); self._m._keep().pop(self._w[0], None); self._m._chg()
    active = property(lambda s: (s._l() or [None])[0], lambda s, x: None)
    active_color = render_color_index = active_index = property(lambda s: (s._l() or [None])[0], lambda s, x: None)

class MatList(Coll):
    """the material slots of some data"""
    def __init__(self, d): self.__dict__["_o"] = d
    def _l(self): return [_mat(i) for i in self._o._d["materials"]]
    def _set(self, l): self._o._d["materials"] = l; self._o._touch()
    def append(self, m): self._set(self._o._d["materials"] + [m._id if m else 0])
    def clear(self): self._set([])
    def pop(self, index=-1):
        l = list(self._o._d["materials"])
        m = l.pop(index)
        self._set(l)
        return _mat(m)
    def __setitem__(self, i, m):
        l = list(self._o._d["materials"])
        l[i] = m._id if m else 0
        self._set(l)
    def keys(self): return [m.name if m else "" for m in self._l()]
    def get(self, k, d=None): return next((q for q in self._l() if q and q.name == k), d)
    def __contains__(self, k): return any(q and (q.name == k if isinstance(k, str) else q == k) for q in self._l())
    def find(self, k): return next((i for i, q in enumerate(self._l()) if q and q.name == k), -1)
def _mat(i): return Material(i) if i in S.ix["materials"] else None

class Datablock(ID):
    _kind, _own = "data", O_DATA
    materials = property(lambda s: MatList(s))
    def _others(self): return [q["name"] for q in S.raw["data"] if q["id"] != self._id and q["kind"] == self._d["kind"]]
    @property
    def users(self): return sum(1 for o in S.raw["objects"] if o["data"] == self._id)
    def copy(self):
        S.flush()
        d = json.loads(json.dumps(self._d))
        d["id"] = S.fresh()
        d["name"] = _unique(d["name"], {q["name"] for q in S.raw["data"]})
        S.raw["data"].append(d)
        S.ix["data"][d["id"]] = d
        n = type(self)(d["id"])
        if d["kind"] == "MESH":
            g = Geo()
            g.set(self._g)
            g.changed = True
            S.mesh[d["id"]] = g
        n._touch()
        return n
    is_editmode = property(lambda s: S.mode == "EDIT")

class Mesh(Datablock):
    _where = "meshes"
    @property
    def _g(self):
        self._d
        if self._id not in S.mesh:
            g = Geo(link.call("mesh_get", {"data": self._id}))
            g.gen = self._d.get("mesh_gen", -1)
            S.mesh[self._id] = g
        return S.mesh[self._id]
    def _chg(self):
        g = self._g
        g.changed, g._n = True, None
        self._touch()
    def _normals(self):
        g = self._g
        if getattr(g, "_n", None) is None:
            g._n = g.normals()
        return g._n
    vertices = property(lambda s: MeshList(s, MeshVertex))
    edges = property(lambda s: MeshList(s, MeshEdge))
    loops = property(lambda s: MeshList(s, MeshLoop))
    polygons = property(lambda s: MeshList(s, MeshPolygon))
    uv_layers = property(lambda s: LayerList(s, ("uv", "UVMap", UVLoop, 2)))
    color_attributes = vertex_colors = property(lambda s: LayerList(s, ("col", "Color", ColLoop, 4)))
    vertex_normals = property(lambda s: [types.SimpleNamespace(vector=v.normal) for v in s.vertices])
    polygon_normals = property(lambda s: [types.SimpleNamespace(vector=v.normal) for v in s.polygons])
    edge_keys = property(lambda s: [e.key for e in s.edges])
    has_custom_normals = False
    shape_keys = None
    @property
    def attributes(self): return Attributes(self)
    @property
    def loop_triangles(self): return [types.SimpleNamespace(index=0, polygon_index=p.index, vertices=(v[0], v[k], v[k + 1]), loops=(p.loop_start, p.loop_start + k, p.loop_start + k + 1), material_index=p.material_index, normal=p.normal, area=geometry.area_tri(*(self._g.pt(i) for i in (v[0], v[k], v[k + 1])))) for p in self.polygons for v in (p.vertices,) for k in range(1, len(v) - 1)]
    def calc_loop_triangles(self): pass
    def calc_normals(self): pass
    calc_normals_split = calc_tangents = free_tangents = lambda s, **k: None
    def from_pydata(self, vertices, edges, faces, shade_flat=True):
        g = Geo()
        g.co = array.array("d", [float(x) for v in _rows(vertices) for x in v])
        if len(g.co) != 3 * len(vertices):
            raise ValueError("from_pydata: every vertex needs three numbers")
        n = len(vertices)
        g.vf = bytearray(n)
        for f in _rows(faces):
            f = [int(i) for i in f]
            if len(f) < 3 or min(f) < 0 or max(f) >= n:
                raise ValueError(f"from_pydata: face {f} does not fit {n} vertices")
            g.add_face(f, 0, 0 if shade_flat else 2)
        for a, b in _rows(edges):
            g.e.extend((int(a), int(b))); g.ef.append(0); g.ec.append(0.0)
        g.link()
        self._g.set(g)
        self._chg()
    def update(self, calc_edges=False, calc_edges_loose=False):
        self._g.fo[-1] = len(self._g.c)
        self._g.link()
        self._chg()
    def validate(self, verbose=False, clean_customdata=True):
        g, o, bad = self._g, Geo(), 0
        o.set(g)
        o.fo, o.c, o.fm, o.ff, o.uv, o.col = array.array("i", [0]), array.array("i"), array.array("h"), bytearray(), g.uv and array.array("d"), g.col and array.array("f")
        for f in range(g.nf):
            v = g.face(f)
            if len(set(v)) != len(v) or len(v) < 3 or min(v) < 0 or max(v) >= g.nv:
                bad += 1
                continue
            a, b = g.fo[f], g.fo[f + 1]
            uv, col, o.uv, o.col = o.uv, o.col, None, None
            o.add_face(v, g.fm[f], g.ff[f])
            o.uv, o.col = uv, col
            if uv is not None:
                uv.extend(g.uv[a * 2:b * 2])
            if col is not None:
                col.extend(g.col[a * 4:b * 4])
        if bad:
            g.set(o)
            g.link()
            self._chg()
        return bad > 0
    def clear_geometry(self): self._g.set(Geo()); self._chg()
    def transform(self, m, shape_keys=False):
        g = self._g
        g.co = array.array("d", [x for i in range(g.nv) for x in (m @ Vector(g.pt(i)))._v[:3]])
        self._chg()
    def flip_normals(self):
        for p in self.polygons:
            p.flip()
    def shade_smooth(self): self._shade(2)
    def shade_flat(self): self._shade(0)
    def _shade(self, b): self._g.ff[:] = bytes((f & ~2) | b for f in self._g.ff); self._chg()
    def set_sharp_from_angle(self, angle=math.pi): S.op("mesh_op", data=self._id, op="shade_auto", angle=angle)
    use_auto_smooth = property(lambda s: False, lambda s, x: S.op("mesh_op", data=s._id, op="shade_auto", angle=s._keep().get("auto_smooth_angle", math.radians(30))) if x else None)
    _quiet = frozenset(("auto_smooth_angle", "use_mirror_x", "remesh_voxel_size"))
    def normals_split_custom_set(self, n): note("custom normals are not kept; use smooth faces and sharp edges")
    normals_split_custom_set_from_vertices = normals_split_custom_set
    total_vert_sel = property(lambda s: sum(f & 1 for f in s._g.vf))
    total_face_sel = property(lambda s: sum(f & 1 for f in s._g.ff))
    total_edge_sel = property(lambda s: sum(f & 1 for f in s._g.ef))
def _rows(x): return x.tolist() if hasattr(x, "tolist") else x
class Attributes(Coll):
    """the built-in ones and one of numbers per corner; others live only in Python"""
    def __init__(self, m): self.__dict__["_m"] = m
    def _l(self):
        m = self._m
        r = [types.SimpleNamespace(name="position", domain="POINT", data_type="FLOAT_VECTOR", data=_As(m.vertices, "co", "vector")), types.SimpleNamespace(name="material_index", domain="FACE", data_type="INT", data=_As(m.polygons, "material_index", "value"))]
        return r + list(m.uv_layers) + list(m.color_attributes) + list(m._keep().get("attrs", {}).values())
    def new(self, name, type, domain):
        m = self._m
        if type in ("FLOAT_COLOR", "BYTE_COLOR"):
            return m.color_attributes.new(name=name, type=type, domain=domain)
        if type == "FLOAT2" and domain == "CORNER":
            return m.uv_layers.new(name=name)
        note(f"the attribute '{name}' does not reach the shaders")
        n = {"POINT": m._g.nv, "EDGE": m._g.ne, "FACE": m._g.nf, "CORNER": len(m._g.c)}[domain]
        a = types.SimpleNamespace(name=name, domain=domain, data_type=type, data=[types.SimpleNamespace(value=0.0, vector=Vector()) for _ in range(n)])
        m._keep().setdefault("attrs", {})[name] = a
        return a
    def remove(self, a): self._m._keep().get("attrs", {}).pop(getattr(a, "name", None), None)
class _As:
    def __init__(self, l, a, b): self.l, self.a, self.b = l, a, b
    def __len__(self): return len(self.l)
    def __getitem__(self, i):
        q, a, b = self.l[i], self.a, self.b
        return type("Attr", (), {b: property(lambda s: getattr(q, a), lambda s, v: setattr(q, a, v))})()
    def __iter__(self): return (self[i] for i in range(len(self.l)))
    def foreach_get(self, n, out): self.l.foreach_get(self.a, out)
    def foreach_set(self, n, x): self.l.foreach_set(self.a, x)

# ── curves, texts, lamps, cameras ─────────────────────────────────────
class SplinePoint(Bl):
    def __init__(self, c, s, i): self.__dict__.update(_c=c, _s=s, _i=i)
    _d = property(lambda s: s._s["p"][s._i])
    def _touch(self): self._c._touch()
    def _v(k):
        def put(s, v):
            s._d[k:k + 3] = [float(q) for q in v][:3]
            s._touch()
        return property(lambda s: Vector(s._d[k:k + 3])._bind(lambda v: put(s, v)), put)
    handle_left, handle_right = _v(3), _v(6)
    def _co(s, v):
        v = [float(q) for q in v]
        s._d[0:3] = v[:3]
        if len(v) > 3:
            s._d[11] = v[3]
        s._touch()
    def _gco(s):
        d = s._d
        return Vector(d[0:3] if s._s["kind"] == 1 else d[0:3] + [d[11]])._bind(lambda v: s._co(v))
    co = property(_gco, _co)
    def _n(k): return property(lambda s: s._d[k], lambda s, x: (s._d.__setitem__(k, float(x)), s._touch())[0])
    tilt, radius, weight = _n(9), _n(10), _n(11)
    _H = ("FREE", "VECTOR", "ALIGNED", "AUTO")
    def _h(k, H=_H):
        def put(s, x):
            if x not in H and x != "AUTO_CLAMPED":
                raise TypeError(f'enum "{x}" not found in {H}')
            s._d[k] = 3 if x == "AUTO_CLAMPED" else H.index(x)
            s._touch()
        return property(lambda s: H[s._d[k]], put)
    handle_left_type, handle_right_type = _h(12), _h(13)
    select = select_control_point = select_left_handle = select_right_handle = hide = property(lambda s: False, lambda s, x: None)
class SplinePoints(Coll):
    def __init__(self, c, s, bez): self.__dict__.update(_c=c, _s=s, _b=bez)
    def _l(self): return [SplinePoint(self._c, self._s, i) for i in range(len(self._s["p"]))] if (self._s["kind"] == 1) == self._b else []
    def add(self, count=1):
        self._s["p"] += [[0.0] * 10 + [1.0, 1.0, 0, 0] for _ in range(count)]
        self._c._touch()
class Spline(Bl):
    def __init__(self, c, s): self.__dict__.update(_c=c, _d=s)
    def _touch(self): self._c._touch()
    type = enum("kind", ("POLY", "BEZIER", "NURBS"))
    use_cyclic_u, order_u = flag("cyclic"), num("order", True, 2, 6)
    resolution_u = num("res", True, 0, 64)
    bezier_points = property(lambda s: SplinePoints(s._c, s._d, True))
    points = property(lambda s: SplinePoints(s._c, s._d, False))
    use_endpoint_u = property(lambda s: True, lambda s, x: None)
    use_smooth = property(lambda s: True, lambda s, x: None)
    material_index = property(lambda s: 0, lambda s, x: None)
    def __eq__(self, o): return isinstance(o, Spline) and o._d is self._d
    def __hash__(self): return id(self._d)
class Splines(Coll):
    def __init__(self, c): self.__dict__["_c"] = c
    def _l(self): return [Spline(self._c, s) for s in self._c._d["splines"]]
    def new(self, type):
        s = {"kind": ("POLY", "BEZIER", "NURBS").index(type), "cyclic": 0, "order": 4, "res": 0, "p": []}
        self._c._d["splines"].append(s)
        SplinePoints(self._c, s, type == "BEZIER").add(1)
        return Spline(self._c, s)
    def remove(self, s): self._c._d["splines"].remove(s._d); self._c._touch()
    def clear(self): self._c._d["splines"].clear(); self._c._touch()
class Curve(Datablock):
    _where = "curves"
    dimensions = enum("dim3", ("2D", "3D"))
    resolution_u, bevel_resolution, use_fill_caps = num("resolution_u", True, 1, 64), num("bevel_resolution", True, 0, 32), flag("use_fill_caps")
    extrude, bevel_depth, offset = num("extrude"), num("bevel_depth"), num("offset")
    splines = property(lambda s: Splines(s))
    _quiet = frozenset(("fill_mode", "render_resolution_u", "resolution_v", "bevel_mode", "twist_mode"))
    _dead = {"fill_mode": "FULL", "render_resolution_u": 0, "bevel_object": None, "taper_object": None, "bevel_mode": "ROUND", "path_duration": 100, "use_path": True}
    shape_keys = None
class TextCurve(Curve):
    def _p(self, x): self._d["text"] = str(x); self._touch()
    body = property(lambda s: s._d["text"], _p)
    size = num("size")
    align_x = enum("align", ("LEFT", "CENTER", "RIGHT"))
    _dead = dict(Curve._dead, align_y="TOP_BASELINE", font=None, space_character=1.0, space_line=1.0)
class Light(Datablock):
    _where = "lights"
    type = enum("type", ("POINT", "SUN", "SPOT", "AREA"))
    color, energy = vec("color", Color), num("energy")
    shadow_soft_size, spot_size, spot_blend, size, size_y, angle = num("shadow_soft_size", lo=0), num("spot_size"), num("spot_blend"), num("size"), num("size_y"), num("angle")
    shape = enum("shape", ("SQUARE", "RECTANGLE", "DISK", "ELLIPSE"))
    _dead = {"use_shadow": True, "use_nodes": False, "node_tree": None, "exposure": 0.0, "use_contact_shadow": False, "specular_factor": 1.0, "diffuse_factor": 1.0}
    materials = property(lambda s: [])
class Camera(Datablock):
    _where = "cameras"
    type = enum("ortho", ("PERSP", "ORTHO"))
    lens, sensor_width, ortho_scale, clip_start, clip_end = num("lens"), num("sensor_width"), num("ortho_scale"), num("clip_start"), num("clip_end")
    angle = property(lambda s: 2 * math.atan(s.sensor_width / 2 / s.lens), lambda s, x: setattr(s, "lens", s.sensor_width / 2 / math.tan(x / 2)))
    angle_x = angle
    angle_y = property(lambda s: 2 * math.atan(math.tan(s.angle / 2) * S.raw["set"]["resolution_y"] / S.raw["set"]["resolution_x"]), lambda s, x: setattr(s, "lens", s.sensor_width / 2 / (math.tan(x / 2) * S.raw["set"]["resolution_x"] / S.raw["set"]["resolution_y"])))
    lens_unit = property(lambda s: "MILLIMETERS", lambda s, x: None)
    def _sh(i): return property(lambda s: s._d["shift"][i], lambda s, x: (s._d["shift"].__setitem__(i, float(x)), s._touch())[0])
    shift_x, shift_y = _sh(0), _sh(1)
    _quiet = frozenset(("display_size", "show_passepartout", "passepartout_alpha", "show_name", "sensor_fit", "sensor_height"))
    _dead = {"sensor_fit": "AUTO", "sensor_height": 24.0, "display_size": 1.0, "show_passepartout": True, "passepartout_alpha": 0.5, "show_background_images": False, "background_images": list}
    dof = property(lambda s: DOF(s))
    materials = property(lambda s: [])
    def view_frame(self, scene=None):
        r = scene.render if scene else None
        a = r.resolution_x / r.resolution_y if r else 1.0
        w = self.sensor_width / 2 / self.lens
        h, w = (w / a, w) if a >= 1 else (w, w * a)
        return tuple(Vector(q) for q in ((w, h, -1), (w, -h, -1), (-w, -h, -1), (-w, h, -1)))
class DOF(Bl):
    def __init__(self, c): self.__dict__["_c"] = c
    _d = property(lambda s: s._c._d)
    def _touch(self): self._c._touch()
    use_dof, focus_distance, aperture_fstop = flag("use_dof"), num("focus_distance"), num("aperture_fstop")
    focus_object = property(lambda s: _obj(s._d["focus_object"]), lambda s, o: (s._d.__setitem__("focus_object", o._id if o else 0), s._touch())[0])
    _dead = {"aperture_blades": 0, "aperture_rotation": 0.0, "aperture_ratio": 1.0}

DATA = {"MESH": Mesh, "CURVE": Curve, "FONT": TextCurve, "LIGHT": Light, "CAMERA": Camera}
def _data(i):
    d = S.ix["data"].get(i)
    return DATA[d["kind"]](i) if d else None
def _obj(i): return Object(i) if i in S.ix["objects"] else None

# ── objects ───────────────────────────────────────────────────────────
class Par(Bl):
    """a modifier or a constraint: values by the table of the engine"""
    _what = "modifiers"
    def __init__(self, o, name): self.__dict__.update(_o=o, _n=name)
    @property
    def _d(self):
        for q in self._o._d[self._what]:
            if q["name"] == self._n:
                return q
        raise ReferenceError(f"{self._n} has been removed")
    def _touch(self): self._o._touch()
    def __eq__(self, o): return isinstance(o, Par) and o._o == self._o and o._n == self._n and o._what == self._what
    def __hash__(self): return hash((self._o._id, self._n))
    def _p(self): return S.pars[self._what][self._d["type"]]
    type = property(lambda s: s._d["type"])
    @property
    def name(self): return self._n
    @name.setter
    def name(self, x):
        d = self._d
        d["name"] = _unique(str(x), {q["name"] for q in self._o._d[self._what] if q is not d})
        self.__dict__["_n"] = d["name"]
        self._touch()
    show_viewport = property(lambda s: bool(s._d["show"]), lambda s, x: (s._d.__setitem__("show", int(bool(x))), s._touch())[0])
    show_render, show_in_editmode, show_on_cage, show_expanded, is_active = (property(lambda s: True, lambda s, x: None) for _ in range(5))
    enabled = show_viewport
    mute = property(lambda s: not s._d["show"], lambda s, x: (s._d.__setitem__("show", int(not x)), s._touch())[0])
    is_valid = True
    _alias = {"ratio": "ratio", "angle_limit": "angle_limit"}
    def __getattr__(self, n):
        if n[:1] != "_" and n not in self._keep():
            p = self._p().get(n)
            if p:
                v = [self._get(i, q) for i, q in p]
                if p[0][1]["key"] == n:
                    return v[0]
                b = p[0][1]["kind"] == 2
                def cb(x):
                    for (i, q), y in zip(p, x):
                        self._put(i, q, y)
                class B(list):
                    def __setitem__(s, i, x): list.__setitem__(s, i, x); cb(s)
                return B(v) if b else Vector(v)._bind(cb)
        return Bl.__getattr__(self, n)
    def _get(self, i, q):
        v = self._d["v"][i]
        k = q["kind"]
        return _obj(self._d["obj"]) if k == 4 else bool(v) if k == 2 else int(v) if k == 1 else q["items"].split("|")[int(v)] if k == 3 else v
    def _put(self, i, q, x):
        k = q["kind"]
        if k == 4:
            if x is not None and not isinstance(x, Object):
                raise TypeError(f"{q['key']}: an Object is needed, not {type(x).__name__}")
            self._d["obj"] = x._id if x else 0
        elif k == 3:
            it = q["items"].split("|")
            if x not in it:
                raise TypeError(f'bpy_struct: item.attr = val: enum "{x}" not found in ({", ".join(map(repr, it))})')
            self._d["v"][i] = it.index(x)
        else:
            self._d["v"][i] = float(x)
        self._touch()
    def __setattr__(self, n, x):
        if n[0] == "_" or hasattr(type(self), n):
            return object.__setattr__(self, n, x)
        p = self._p().get(n)
        if not p:
            if n == "texture" and self.type == "DISPLACE":
                self._keep()[n] = x
                if x:
                    x._users.append(self)
                    x._send()
                else:
                    self.texture_type = "NONE"
                return
            return Bl.__setattr__(self, n, x)
        if p[0][1]["key"] == n:
            return self._put(*p[0], x)
        if isinstance(x, (int, float)):
            x = [x] * len(p)
        if len(x) != len(p):
            raise ValueError(f"{type(self).__name__}.{n}: {len(p)} values needed")
        for (i, q), y in zip(p, x):
            self._put(i, q, y)
    def keyframe_insert(self, data_path, index=-1, frame=None, **k): return _key(self, O_OBJ, self._o._id, f'{self._what}["{self._n}"].{data_path}', index, frame, data_path)
    def _keep(self): return S.local.setdefault((self._what, self._o._id, self._n), {})
class Modifier(Par):
    _quiet = frozenset(("solver", "use_self", "use_limit_surface", "quality", "use_creases", "use_custom_normals", "harden_normals", "offset_type", "miter_outer", "miter_inner", "loop_slide", "use_clip", "material", "uv_smooth", "boundary_smooth", "use_dissolve_boundaries", "use_collapse_triangulate", "double_threshold", "use_quality_normals", "use_smooth_shade", "use_even_thickness", "use_boundary", "quad_method", "ngon_method", "adaptivity", "mode", "fit_type", "wrap_method", "wrap_mode", "mass", "tension_stiffness", "compression_stiffness", "shear_stiffness", "bending_stiffness", "bending_model", "pin_stiffness", "vertex_group_mass", "use_self_collision", "distance_min", "self_distance_min", "collision_quality", "use_pressure"))
    settings = collision_settings = property(lambda s: s if s.type == "CLOTH" else None)      # Blender keeps them in there
class Constraint(Par):
    _what = "constraints"
    target_space = owner_space = property(lambda s: "WORLD", lambda s, x: None)
    subtarget = ""
class ParList(Coll):
    def __init__(self, o, cls): self.__dict__.update(_o=o, _c=cls)
    def _l(self): return [self._c(self._o, q["name"]) for q in self._o._d[self._c._what]]
    def new(self, name=None, type=None):
        if type is None:
            name, type = None, name
        t = S.pars[self._c._what]
        if type not in t:
            raise TypeError(f'enum "{type}" is not supported by b3D; available are {", ".join(sorted(t))}')
        l = self._o._d[self._c._what]
        d = {"type": type, "name": _unique(name or type.replace("_", " ").title(), {q["name"] for q in l}), "show": 1, "obj": 0, "v": list(S.defaults[self._c._what][type])}
        l.append(d)
        self._o._touch()
        return self._c(self._o, d["name"])
    def remove(self, m): self._o._d[self._c._what].remove(m._d); self._o._touch()
    def clear(self): self._o._d[self._c._what].clear(); self._o._touch()
    def move(self, a, b): l = self._o._d[self._c._what]; l.insert(b, l.pop(a)); self._o._touch()
    active = property(lambda s: (s._l() or [None])[-1], lambda s, x: None)

ROT = ("XYZ", "XZY", "YXZ", "YZX", "ZXY", "ZYX", "QUATERNION")
class Slot(Bl):
    def __init__(self, o, i): self.__dict__.update(_o=o, slot_index=i)
    def _p(self, m): self._o.data.materials[self.slot_index] = m
    material = property(lambda s: s._o.data.materials[s.slot_index], _p)
    name = property(lambda s: s.material.name if s.material else "")
    link = property(lambda s: "DATA", lambda s, x: None)
class Object(ID):
    _kind, _where, _own = "objects", "objects", O_OBJ
    location, scale = vec("location"), vec("scale")
    delta_location = delta_scale = property(lambda s: Vector(), lambda s, x: note("delta transforms have no effect here"))
    color = vec("color", Vector)
    rotation_mode = enum("rotation_mode", ROT)
    def _ge(s):
        def cb(v):
            s._d["rotation_euler"] = list(v)
            s._touch()
        m = s.rotation_mode
        return Euler(s._d["rotation_euler"], "XYZ" if m == "QUATERNION" else m)._bind(cb)
    def _pe(s, x):
        if isinstance(x, (Quaternion, Matrix)):
            x = x.to_euler()
        x = [float(q) for q in x]
        if len(x) != 3:
            raise ValueError("Object.rotation_euler: three angles are needed")
        s._d["rotation_euler"] = x
        s._touch()
    rotation_euler = property(_ge, _pe)
    rotation_quaternion = vec("rotation_quaternion", Quaternion)
    @property
    def rotation_axis_angle(self): return [self.rotation_quaternion.angle, *self.rotation_quaternion.axis]
    hide_viewport, hide_render = flag("hide_viewport"), flag("hide_render")
    def hide_get(self, view_layer=None): return self.hide_viewport
    def hide_set(self, x, view_layer=None): self.hide_viewport = x
    def visible_get(self, view_layer=None, viewport=None):
        c = self._d["collection"]
        while c > 0 and c in S.ix["collections"]:
            q = S.ix["collections"][c]
            if q["hide_viewport"]:
                return False
            c = q["parent"]
        return c >= 0 and not self.hide_viewport
    def select_get(self, view_layer=None): return bool(self._d["select"])
    def select_set(self, x, view_layer=None):
        if self._d["collection"] < 0:
            raise RuntimeError(f"Error: Object '{self.name}' can't be selected because it is not in View Layer 'ViewLayer'!")
        self._d["select"] = int(bool(x))
        self._touch()
    display_type = property(lambda s: ("TEXTURED", "WIRE", "BOUNDS")[s._d["display"]], lambda s, x: (s._d.__setitem__("display", {"WIRE": 1, "BOUNDS": 2}.get(x, 0)), s._touch())[0])
    _quiet = frozenset(("show_name", "show_axis", "show_in_front", "show_wire", "show_all_edges", "empty_display_size", "empty_display_type", "display", "hide_select", "active_material_index", "show_bounds", "is_shadow_catcher", "is_holdout", "pass_index", "visible_shadow", "visible_camera", "track_axis", "up_axis", "lock_location", "lock_rotation", "lock_scale"))
    _dead = {"show_name": False, "show_in_front": False, "show_wire": False, "empty_display_type": "PLAIN_AXES", "empty_display_size": 1.0, "hide_select": False, "active_material_index": 0, "instance_type": "NONE", "instance_collection": None, "is_instancer": False, "vertex_groups": None, "particle_systems": list, "animation_visualization": None, "pose": None, "rigid_body": None, "field": None, "active_shape_key": None, "pass_index": 0, "hide_probe_volume": False}
    @property
    def vertex_groups(self): return Groups(self)
    is_from_instancer = False
    @property
    def type(self):
        d = S.ix["data"].get(self._d["data"])
        return d["kind"] if d else "EMPTY"
    data = property(lambda s: _data(s._d["data"]))
    @data.setter
    def data(self, x): self._d["data"] = x._id if x else 0; self._touch()
    @property
    def mode(self): return S.mode if bpy.context.active_object == self or (S.mode == "EDIT" and self._d["select"]) else "OBJECT"
    parent = property(lambda s: _obj(s._d["parent"]))
    @parent.setter
    def parent(self, p):
        if p is not None and (p == self or self in _ancestors(p)):
            raise RuntimeError("Error: Loop in parents")
        self._d["parent"] = p._id if p else 0
        self._touch()
    parent_type = property(lambda s: "OBJECT", lambda s, x: None if x == "OBJECT" else note(f"parent_type {x} is not supported"))
    parent_bone = ""
    children = property(lambda s: tuple(Object(q["id"]) for q in S.raw["objects"] if q["parent"] == s._id))
    @property
    def children_recursive(self): return [x for c in self.children for x in (c, *c.children_recursive)]
    def _m12(k):
        def g(s): r = s._d[k]; return Matrix([r[0:4], r[4:8], r[8:12], (0, 0, 0, 1)])
        return g
    @property
    def matrix_world(self):
        S.sync()
        return Object._w(self)._bind(lambda m: setattr(self, "matrix_world", m))
    _w = _m12("world")
    @matrix_world.setter
    def matrix_world(self, m):
        m = m.to_4x4() if isinstance(m, Matrix) else Matrix(m)
        p = self.parent
        self.matrix_basis = (p.matrix_world @ self.matrix_parent_inverse).inverted_safe() @ m if p else m
    @property
    def matrix_basis(self):
        r = self.rotation_quaternion if self.rotation_mode == "QUATERNION" else self.rotation_euler
        return Matrix.LocRotScale(self.location, r, self.scale)
    @matrix_basis.setter
    def matrix_basis(self, m):
        l, q, s = m.decompose()
        self._d.update(location=l._v, scale=s._v, rotation_quaternion=q._v)
        mode = self.rotation_mode
        self._d["rotation_euler"] = q.to_euler("XYZ" if mode == "QUATERNION" else mode)._v
        self._touch()
    @property
    def matrix_local(self): return self.parent.matrix_world.inverted_safe() @ self.matrix_world if self.parent else self.matrix_world
    @matrix_local.setter
    def matrix_local(self, m): self.matrix_basis = self.matrix_parent_inverse.inverted_safe() @ m if self.parent else m
    _pi = _m12("pinv")
    matrix_parent_inverse = property(lambda s: s._pi()._bind(lambda m: setattr(s, "matrix_parent_inverse", m)))
    @matrix_parent_inverse.setter
    def matrix_parent_inverse(self, m): self._d["pinv"] = [q for r in m._r[:3] for q in r]; self._touch()
    @property
    def bound_box(self):
        S.sync()
        a = self._d.get("bounds", [0.0] * 6)
        return [[a[0 if x < 0 else 3], a[1 if y < 0 else 4], a[2 if z < 0 else 5]] for x, y, z in ((-1, -1, -1), (-1, -1, 1), (-1, 1, 1), (-1, 1, -1), (1, -1, -1), (1, -1, 1), (1, 1, 1), (1, 1, -1))]
    @property
    def dimensions(self):
        S.sync()
        a, s = self._d.get("bounds", [0.0] * 6), self._w().to_scale()
        return Vector([(a[i + 3] - a[i]) * abs(s[i]) for i in range(3)])._bind(lambda v: setattr(self, "dimensions", v))
    @dimensions.setter
    def dimensions(self, v):
        d = self.dimensions
        self.scale = [s * x / q if q > 1e-12 else s for s, x, q in zip(self.scale, v, d)]
    modifiers = property(lambda s: ParList(s, Modifier))
    constraints = property(lambda s: ParList(s, Constraint))
    @property
    def material_slots(self): return Coll(lambda: [Slot(self, i) for i in range(len(self.data.materials))] if self.type in ("MESH", "CURVE", "FONT") else [])
    @property
    def active_material(self):
        l = self.material_slots
        i = min(self.active_material_index, len(l) - 1)
        return l[i].material if l else None
    @active_material.setter
    def active_material(self, m):
        l = self.data.materials
        if l:
            l[min(self.active_material_index, len(l) - 1)] = m
        else:
            l.append(m)
    @property
    def users_collection(self): return tuple(c for c in [Collection(self._d["collection"])] if self._d["collection"] >= 0)
    users_scene = property(lambda s: (bpy.context.scene,) if s._d["collection"] >= 0 else ())
    cycles = property(lambda s: Loose(s._keep().setdefault("cycles", {}), "CyclesObjectSettings"))
    def copy(self):
        d = json.loads(json.dumps(self._d))
        d.update(id=S.fresh(), name=_unique(d["name"], {q["name"] for q in S.raw["objects"]}), collection=-1, select=0)
        S.raw["objects"].append(d)
        S.ix["objects"][d["id"]] = d
        o = Object(d["id"])
        o._touch()
        return o
    def evaluated_get(self, dg): return Evaluated(self._id)
    def to_mesh(self, preserve_all_data_layers=False, depsgraph=None): return self.evaluated_get(depsgraph).to_mesh()
    def to_mesh_clear(self): pass
    def update_from_editmode(self): return True
    def ray_cast(self, origin, direction, distance=1e30, depsgraph=None):
        w = self.matrix_world
        i = w.inverted_safe()
        r = link.call("ray_cast", {"id": self._id, "origin": list(w @ Vector(origin)), "direction": list(w.to_3x3() @ Vector(direction))})
        p = i @ Vector(r["location"])
        return (True, p, (w.to_3x3().transposed() @ Vector(r["normal"])).normalized(), r["face"]) if r["id"] and (p - Vector(origin)).length <= distance else (False, Vector(), Vector(), -1)
    def closest_point_on_mesh(self, origin, distance=1e30, depsgraph=None):
        p, n, i, d = BVHTree.FromObject(self).find_nearest(origin, distance)
        return (True, p, n, i) if p else (False, Vector(), Vector(), -1)
    def calc_matrix_camera(self, depsgraph=None, x=1, y=1, scale_x=1.0, scale_y=1.0):
        c, a = self.data, x * scale_x / (y * scale_y)
        w = c.ortho_scale / 2 if c.type == "ORTHO" else c.sensor_width / 2 / c.lens
        sx, sy = c.shift_x * 2 * w, c.shift_y * 2 * w
        w, h = (w, w / a) if a >= 1 else (w * a, w)
        n, f = c.clip_start, c.clip_end
        if c.type == "ORTHO":
            return Matrix(((1 / w, 0, 0, -sx / w), (0, 1 / h, 0, -sy / h), (0, 0, -2 / (f - n), -(f + n) / (f - n)), (0, 0, 0, 1)))
        return Matrix(((1 / w, 0, sx / w, 0), (0, 1 / h, sy / h, 0), (0, 0, (f + n) / (n - f), 2 * f * n / (n - f)), (0, 0, -1, 0)))
    def shape_key_add(self, name="Key", from_mix=True): raise RuntimeError("b3D does not support shape keys")
    def convert_space(self, pose_bone=None, matrix=None, from_space="WORLD", to_space="WORLD"): return matrix
def _ancestors(o):
    r = []
    while o is not None and o not in r:
        r.append(o)
        o = o.parent
    return r
class Evaluated(Object):
    """an object with its modifiers"""
    is_evaluated = True
    original = property(lambda s: Object(s._id))
    def to_mesh(self, preserve_all_data_layers=False, depsgraph=None):
        S.flush()
        j = link.call("mesh_get", {"object": self._id})
        if S.stale:
            S.pull()
        m = TempMesh(Geo(j), Object(self._id))
        return m
    @property
    def data(self): return self.to_mesh() if self.type == "MESH" else _data(self._d["data"])
class TempMesh(Mesh):
    def __init__(self, g, o): self.__dict__.update(_id=0, _geo=g, _of=o)
    _g = property(lambda s: s._geo)
    _d = property(lambda s: {"name": s._of.name, "materials": s._of.data._d["materials"], "kind": "MESH"})
    def _chg(self): self._geo._n = None
    def _touch(self): pass
class Groups(Coll):
    """vertex groups are remembered while the script runs; nothing in the engine uses them"""
    def __init__(self, o): self.__dict__["_o"] = o
    def _l(self): return self._o._keep().setdefault("groups", [])
    def new(self, name="Group"):
        note("vertex groups have no effect here")
        g = types.SimpleNamespace(name=name, index=len(self), w={}, lock_weight=False)
        g.add = lambda ix, weight, kind="REPLACE": g.w.update({i: weight for i in ix})
        g.remove = lambda ix: [g.w.pop(i, None) for i in ix]
        g.weight = lambda i: g.w[i]
        self._l().append(g)
        return g
    def remove(self, g): self._l().remove(g)
    def clear(self): self._l().clear()
    active = property(lambda s: (s._l() or [None])[-1], lambda s, x: None)
    active_index = property(lambda s: len(s) - 1, lambda s, x: None)

# ── collections ───────────────────────────────────────────────────────
class CollObjects(Coll):
    def __init__(self, c): self.__dict__["_c"] = c
    def _l(self): return [Object(q["id"]) for q in S.raw["objects"] if q["collection"] == self._c._id]
    def link(self, o):
        if o._d["collection"] == self._c._id:
            raise RuntimeError(f"Error: Object '{o.name}' already in collection '{self._c.name}'")
        if o._d["collection"] > 0:
            note(f"an object is in one collection here: '{o.name}' moves to '{self._c.name}'")
        o._d["collection"] = self._c._id
        o._touch()
    def unlink(self, o):
        if o._d["collection"] == self._c._id:
            o._d["collection"] = -1
            o._touch()
        elif not o._keep().get("moved"):
            pass
class CollChildren(Coll):
    def __init__(self, c): self.__dict__["_c"] = c
    def _l(self): return [Collection(q["id"]) for q in S.raw["collections"] if q["parent"] == self._c._id]
    def link(self, c): c._d["parent"] = self._c._id; c._touch()
    def unlink(self, c): c._d["parent"] = -1; c._touch()
class Collection(ID):
    _kind, _where = "collections", "collections"
    @property
    def _d(self): return {"id": 0, "name": "Scene Collection", "parent": -1, "hide_viewport": 0, "hide_render": 0} if self._id == 0 else ID._d.fget(self)
    def _touch(self):
        if self._id:
            S.touch("collections", self._id)
    objects = property(lambda s: CollObjects(s))
    children = property(lambda s: CollChildren(s))
    @property
    def children_recursive(self): return [x for c in self.children for x in (c, *c.children_recursive)]
    @property
    def all_objects(self): return Coll(lambda: [o for c in (self, *self.children_recursive) for o in c.objects])
    hide_viewport, hide_render = flag("hide_viewport"), flag("hide_render")
    _quiet = frozenset(("color_tag", "hide_select", "instance_offset"))
    _dead = {"color_tag": "NONE", "hide_select": False}
class LayerCollection(Bl):
    def __init__(self, c): self.__dict__["_c"] = c
    collection = property(lambda s: s._c)
    name = property(lambda s: s._c.name)
    children = property(lambda s: Coll(lambda: [LayerCollection(c) for c in s._c.children]))
    exclude = property(lambda s: s._c.hide_viewport, lambda s, x: (setattr(s._c, "hide_viewport", x), setattr(s._c, "hide_render", x))[0])
    hide_viewport = exclude
    is_visible = property(lambda s: not s._c.hide_viewport)

# ── materials and their nodes ─────────────────────────────────────────
NIN = ("VALUE", "INT", "BOOLEAN", "VALUE", "OBJECT", "VALUE", "RGBA", "VECTOR", "SHADER")
class Socket(Bl):
    def __init__(self, node, i, out): self.__dict__.update(node=node, _i=i, is_output=out)
    def __eq__(self, o): return isinstance(o, Socket) and o.node == self.node and o._i == self._i and o.is_output == self.is_output
    def __hash__(self): return hash((self.node.name, self._i, self.is_output))
    @property
    def _def(self): return S.ndef[self.node._d["type"]]
    @property
    def name(self): return self._def["out"].split("|")[self._i] if self.is_output else self._def["in"][self._i][0]
    identifier = label = name
    @property
    def type(self):
        if not self.is_output:
            return NIN[self._def["in"][self._i][1]]
        n, t = self.name, self.node._d["type"]
        if t == "ShaderNodeMix":
            return ("VALUE", "VECTOR", "RGBA")[self._i]
        return "SHADER" if n in ("BSDF", "BSSRDF", "Shader", "Emission", "Background") else "RGBA" if n in ("Color", "Image", "Result") and t not in ("ShaderNodeMapRange", "ShaderNodeClamp") else "VECTOR" if n in ("Vector", "Normal", "Generated", "UV", "Object", "Camera", "Window", "Reflection", "Position", "Tangent", "True Normal", "Incoming", "Location", "Displacement") else "VALUE"
    bl_idname = property(lambda s: "NodeSocket" + {"VALUE": "Float", "RGBA": "Color", "VECTOR": "Vector", "SHADER": "Shader"}.get(s.type, "Float"))
    @property
    def enabled(self):
        if self.node._d["type"] != "ShaderNodeMix":
            return True
        t = int(self.node._d["p"][0])
        return self._i == t if self.is_output else self._i in ((0, 2, 3), (0, 4, 5), (0, 6, 7))[min(t, 2)]
    _e = property(lambda s: s.node._d["in"][0 if s.is_output else s._i])
    def _n(self): return {"RGBA": 4, "VECTOR": 3}.get(self.type, 1)
    @property
    def default_value(self):
        if self.type == "SHADER":
            raise AttributeError("'NodeSocketShader' object has no attribute 'default_value'")
        n = self._n()
        return self._e[0] if n == 1 else Vector(self._e[:n])._bind(lambda v: setattr(self, "default_value", v))
    @default_value.setter
    def default_value(self, x):
        n = self._n()
        if self.type == "SHADER":
            raise AttributeError("'NodeSocketShader' object has no attribute 'default_value'")
        if n == 1:
            if hasattr(x, "__len__"):
                raise TypeError(f"bpy_struct: item.attr = val: NodeSocketFloat.default_value expected a float type, not {type(x).__name__}")
            self._e[0:4] = [float(x)] * 3 + [1.0] if False else [float(x)] + self._e[1:4]
        else:
            x = [float(x)] * n if isinstance(x, (int, float)) else [float(q) for q in x]
            if len(x) == 3 and n == 4 or len(x) != n:
                raise ValueError(f"bpy_struct: item.attr = val: sequences of dimension 0 should contain {n} items, not {len(x)}")
            self._e[0:n] = x
        self.node._touch()
    links = property(lambda s: [l for l in s.node._t.links if (l.from_socket if s.is_output else l.to_socket) == s])
    is_linked = property(lambda s: bool(s.links) if s.is_output else s._e[4] >= 0)
    hide = hide_value = property(lambda s: False, lambda s, x: None)
    def keyframe_insert(self, data_path="default_value", index=-1, frame=None, **k):
        t = self.node._t
        return _key(self, *t._anim(), f'nodes["{self.node.name}"].inputs[{self._i}].default_value', index, frame, "default_value")
class SocketList(Coll):
    def __init__(self, node, out): self.__dict__.update(_n=node, _o=out)
    def _l(self):
        d = S.ndef[self._n._d["type"]]
        n = len([q for q in d["out"].split("|") if q]) if self._o else len(d["in"])
        return [Socket(self._n, i, self._o) for i in range(n)]
class RampElem(Bl):
    def __init__(self, n, e): self.__dict__.update(_n=n, _e=e)
    position = property(lambda s: s._e[0], lambda s, x: (s._e.__setitem__(0, float(x)), s._n._d["ramp"].sort(key=lambda q: q[0]), s._n._touch())[0])
    def _pc(self, v): self._e[1:5] = [float(q) for q in v] if len(v) == 4 else [float(q) for q in v] + [1.0]; self._n._touch()
    color = property(lambda s: Vector(s._e[1:5])._bind(s._pc), _pc)
    alpha = property(lambda s: s._e[4], lambda s, x: (s._e.__setitem__(4, float(x)), s._n._touch())[0])
class RampElems(Coll):
    def __init__(self, n): self.__dict__["_n"] = n
    def _l(self): return [RampElem(self._n, e) for e in self._n._d["ramp"]]
    def new(self, position):
        if len(self) >= 12:
            raise RuntimeError("b3D: a colour ramp has at most 12 colours")
        e = [float(position), 0.0, 0.0, 0.0, 1.0]
        self._n._d["ramp"].append(e)
        self._n._d["ramp"].sort(key=lambda q: q[0])
        self._n._touch()
        return RampElem(self._n, e)
    def remove(self, e): self._n._d["ramp"].remove(e._e); self._n._touch()
class ColorRamp(Bl):
    def __init__(self, n): self.__dict__["_n"] = n
    elements = property(lambda s: RampElems(s._n))
    interpolation = property(lambda s: s._n._pget("interpolation"), lambda s, x: s._n._pset("interpolation", x))
    _quiet = frozenset(("color_mode", "hue_interpolation"))
class Node(Bl):
    _quiet = frozenset(("label", "width", "height", "hide", "select", "use_custom_color", "color", "parent", "show_texture", "mute", "distribution", "subsurface_method", "use_clamp", "sky_type", "air_density", "dust_density", "ozone_density", "altitude", "is_active_output", "target", "uv_map", "layer_name", "attribute_name", "from_instancer", "show_preview", "warning_propagation"))
    _dead = {"label": "", "width": 140.0, "height": 100.0, "hide": False, "select": False, "parent": None, "mute": False, "distribution": "MULTI_GGX", "is_active_output": True, "target": "ALL"}
    def __init__(self, t, name): self.__dict__.update(_t=t, _n=name)
    @property
    def _d(self):
        for q in self._t._nodes():
            if q["name"] == self._n:
                return q
        raise ReferenceError(f"node '{self._n}' has been removed")
    def _touch(self): self._t._touch()
    def __eq__(self, o): return isinstance(o, Node) and o._n == self._n and o._t == self._t
    def __hash__(self): return hash(self._n)
    def __repr__(self): return f"<Node '{self._n}' {self.bl_idname}>"
    def _keep(self): return S.local.setdefault(("node", self._t._key(), self._n), {})
    @property
    def name(self): return self._n
    @name.setter
    def name(self, x):
        d = self._d
        d["name"] = _unique(str(x), {q["name"] for q in self._t._nodes() if q is not d})
        self.__dict__["_n"] = d["name"]
        self._touch()
    bl_idname = property(lambda s: s._d["type"])
    type = property(lambda s: S.ndef[s._d["type"]]["type"])
    bl_label = property(lambda s: s._n)
    location = property(lambda s: Vector((s._d["x"], s._d["y"]))._bind(lambda v: setattr(s, "location", v)), lambda s, v: (s._d.update(x=float(v[0]), y=float(v[1])), s._touch())[0])
    dimensions = property(lambda s: Vector((140, 100)))
    inputs = property(lambda s: SocketList(s, False))
    outputs = property(lambda s: SocketList(s, True))
    color_ramp = property(lambda s: ColorRamp(s) if s.type == "VALTORGB" else Bl.__getattr__(s, "color_ramp"))
    @property
    def image(self):
        if self.type not in ("TEX_IMAGE", "TEX_ENVIRONMENT"):
            return Bl.__getattr__(self, "image")
        return Image(self._d["img"]) if self._d["img"] in S.ix["images"] else None
    @image.setter
    def image(self, m):
        self._d["img"] = m._id if m else 0
        if m and self.type == "TEX_IMAGE":
            self._pset("non_color", m.colorspace_settings.name == "Non-Color")
        self._touch()
    def _pix(self, n):
        for i, q in enumerate(S.ndef[self._d["type"]]["p"]):
            if q["key"] == n:
                return i, q
        return None, None
    def _pget(self, n):
        i, q = self._pix(n)
        v = self._d["p"][i]
        return q["items"].split("|")[int(v)] if q["kind"] == 3 else bool(v) if q["kind"] == 2 else int(v) if q["kind"] == 1 else v
    def _pset(self, n, x):
        i, q = self._pix(n)
        if q["kind"] == 3:
            it = q["items"].split("|")
            if x not in it:
                raise TypeError(f'bpy_struct: item.attr = val: enum "{x}" not found in ({", ".join(map(repr, it))})')
            x = it.index(x)
        self._d["p"][i] = float(x)
        self._touch()
    def __getattr__(self, n):
        if n[:1] != "_" and self._pix(n)[1]:
            return self._pget(n)
        return Bl.__getattr__(self, n)
    def __setattr__(self, n, x):
        if n[0] != "_" and not hasattr(type(self), n) and self._pix(n)[1]:
            return self._pset(n, x)
        Bl.__setattr__(self, n, x)
class Link_(Bl):
    def __init__(self, t, a, b): self.__dict__.update(from_socket=a, to_socket=b, from_node=a.node, to_node=b.node, is_valid=True)
class LinkList(Coll):
    def __init__(self, t): self.__dict__["_t"] = t
    def _l(self):
        t, r, n = self._t, [], self._t._nodes()
        for q in n:
            for i, s in enumerate(q["in"]):
                if s[4] >= 0:
                    r.append(Link_(t, Socket(Node(t, n[s[4]]["name"]), s[5], True), Socket(Node(t, q["name"]), i, False)))
        return r
    def new(self, a, b, verify_limits=True):
        if a.is_output == b.is_output:
            raise RuntimeError("Error: a link needs one output and one input")
        if b.is_output:
            a, b = b, a
        b._e[4:6] = [self._t._nodes().index(a.node._d), a._i]
        self._t._touch()
        return Link_(self._t, a, b)
    def remove(self, l): l.to_socket._e[4:6] = [-1, 0]; self._t._touch()
    def clear(self):
        for l in self._l():
            self.remove(l)
class NodeList(Coll):
    def __init__(self, t): self.__dict__["_t"] = t
    def _l(self): return [Node(self._t, q["name"]) for q in self._t._nodes()]
    def new(self, type):
        type = {"ShaderNodeBsdfGlossy": "ShaderNodeBsdfAnisotropic", "ShaderNodeTexMusgrave": "ShaderNodeTexNoise"}.get(type, type)
        if type not in S.ndef:
            raise RuntimeError(f"Error: Node type {type} undefined in b3D; available are {', '.join(sorted(S.ndef))}")
        d = S.ndef[type]
        n = {"BSDF_PRINCIPLED": "Principled BSDF", "OUTPUT_MATERIAL": "Material Output", "OUTPUT_WORLD": "World Output", "MIX_SHADER": "Mix Shader", "VALTORGB": "Color Ramp", "TEX_IMAGE": "Image Texture", "TEX_ENVIRONMENT": "Environment Texture", "TEX_COORD": "Texture Coordinate", "TEX_SKY": "Sky Texture", "NORMAL_MAP": "Normal Map", "MAP_RANGE": "Map Range"}.get(d["type"], re.sub(r"(?<=[a-z])(?=[A-Z])", " ", re.sub(r"^ShaderNode(Tex|Bsdf)?", "", type)) + (" Texture" if "NodeTex" in type else " BSDF" if "NodeBsdf" in type else ""))
        l = self._t._nodes()
        q = {"type": type, "name": _unique(n, {x["name"] for x in l}), "x": 0.0, "y": 0.0, "img": 0, "in": [list(map(float, i[2:6])) + [-1, 0] for i in d["in"]], "p": [p["def"] for p in d["p"]] + [0.0] * (6 - len(d["p"]))}
        if d["type"] == "VALTORGB":
            q["ramp"] = [[0.0, 0.0, 0.0, 0.0, 1.0], [1.0, 1.0, 1.0, 1.0, 1.0]]
        l.append(q)
        self._t._touch()
        return Node(self._t, q["name"])
    def remove(self, n):
        l = self._t._nodes()
        k = l.index(n._d)
        del l[k]
        for q in l:
            for s in q["in"]:
                if s[4] == k:
                    s[4:6] = [-1, 0]
                elif s[4] > k:
                    s[4] -= 1
        self._t._touch()
    def clear(self): self._t._nodes().clear(); self._t._touch()
    active = property(lambda s: (s._l() or [None])[0], lambda s, x: None)
class NodeTree(Bl):
    type = bl_idname = "ShaderNodeTree"
    def __init__(self, o): self.__dict__["_o"] = o
    def __eq__(self, o): return isinstance(o, NodeTree) and o._o == self._o
    def __hash__(self): return hash(self._o)
    def _nodes(self): return self._o._d["nodes"]
    def _touch(self): self._o._touch()
    def _anim(self): return self._o._anim()
    def _key(self): return (self._o._kind, self._o._id)
    name = "Shader Nodetree"
    nodes = property(lambda s: NodeList(s))
    links = property(lambda s: LinkList(s))
    animation_data = property(lambda s: s._o.animation_data)
    def get_output_node(self, target): return next((n for n in self.nodes if n.type.startswith("OUTPUT")), None)
    def update_tag(self): pass
class Shaded(ID):
    use_nodes = property(lambda s: True, lambda s, x: None)
    node_tree = property(lambda s: NodeTree(s))
def _pval(i, n=1):
    """a value of the principled node that older scripts set on the material itself"""
    def f(s): return next((q for q in s._d["nodes"] if q["type"] == "ShaderNodeBsdfPrincipled"), None)
    def g(s): q = f(s); return q["in"][i][0] if q else 0.0
    def p(s, x):
        q = f(s)
        if q:
            q["in"][i][0] = float(x)
            s._touch()
    return property(g, p)
class Material(Shaded):
    _kind, _where, _own = "materials", "materials", O_MAT
    diffuse_color = vec("diffuse_color")
    metallic, roughness = _pval(1), _pval(2)
    _quiet = frozenset(("blend_method", "shadow_method", "use_screen_refraction", "refraction_depth", "use_backface_culling", "show_transparent_back", "alpha_threshold", "surface_render_method", "use_raytrace_refraction", "use_transparency_overlap", "displacement_method", "pass_index", "specular_intensity", "use_sss_translucency", "thickness_mode"))
    _dead = {"blend_method": "HASHED", "use_backface_culling": False, "surface_render_method": "DITHERED", "displacement_method": "BUMP", "is_grease_pencil": False, "grease_pencil": None, "pass_index": 0, "specular_intensity": 0.5}
    cycles = property(lambda s: Loose(s._keep().setdefault("cycles", {}), "CyclesMaterialSettings"))
    @property
    def users(self): return sum(d["materials"].count(self._id) for d in S.raw["data"])
    def copy(self):
        d = json.loads(json.dumps(self._d))
        d.update(id=S.fresh(), name=_unique(d["name"], {q["name"] for q in S.raw["materials"]}))
        S.raw["materials"].append(d)
        S.ix["materials"][d["id"]] = d
        m = Material(d["id"])
        m._touch()
        return m
class World(Shaded):
    _kind, _where, _own = "world", "worlds", O_WORLD
    _d = property(lambda s: S.raw["world"])
    def _touch(self): S.touch_top("world")
    def _others(self): return []
    def _bg(self): return next((q for q in self._d["nodes"] if q["type"] == "ShaderNodeBackground"), None)
    @property
    def color(self): q = self._bg(); return Color(q["in"][0][:3] if q else (0, 0, 0))._bind(lambda v: setattr(self, "color", v))
    @color.setter
    def color(self, v):
        q = self._bg()
        if q:
            q["in"][0][:3] = [float(x) for x in v][:3]
            self._touch()
    _dead = {"light_settings": lambda: Loose({}, "WorldLighting"), "mist_settings": lambda: Loose({}, "WorldMistSettings"), "cycles": lambda: Loose({}, "CyclesWorldSettings")}
class Loose(Bl):
    """settings that are kept but do nothing"""
    def __init__(self, d, name): self.__dict__.update(_x=d, _nm=name)
    def __setattr__(self, n, x):
        if n not in self._x:
            note(f"{self._nm}.{n} has no effect here")
        self._x[n] = x
    def __getattr__(self, n):
        if n[:2] == "__" or n not in self._x:
            raise AttributeError(f"'{self._nm}' object has no attribute '{n}'")
        return self._x[n]

# ── pictures ──────────────────────────────────────────────────────────
def png_bytes(w, h, rgba):
    raw = b"".join(b"\0" + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))
    c = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return b"\x89PNG\r\n\x1a\n" + c(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + c(b"IDAT", zlib.compress(raw, 4)) + c(b"IEND", b"")
def hdr_bytes(w, h, px):
    out = bytearray(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n" + f"-Y {h} +X {w}\n".encode())
    for i in range(w * h):
        r, g, b = px[i * 4:i * 4 + 3]
        m = max(r, g, b)
        if m < 1e-32:
            out += b"\0\0\0\0"
        else:
            f, e = math.frexp(m)
            f = f * 256 / m
            out += bytes((min(255, int(r * f)), min(255, int(g * f)), min(255, int(b * f)), e + 128))
    return bytes(out)
class Pixels:
    """four numbers per point, the lowest row first"""
    def __init__(self, m): self.m = m
    def _a(self): return self.m._floats()
    def __len__(self): return self.m.size[0] * self.m.size[1] * 4
    def __getitem__(self, i): q = self._a()[i]; return q.tolist() if isinstance(i, slice) else q
    def __setitem__(self, i, x):
        a = self._a()
        a[i] = array.array("f", [float(q) for q in _flat(x)]) if isinstance(i, slice) else float(x)
        self.m._store(a)
    def __iter__(self): return iter(self._a().tolist())
    def foreach_get(self, out):
        a = self._a()
        if hasattr(out, "dtype"):
            import numpy as np
            out[:] = np.frombuffer(a, dtype=np.float32)
        else:
            out[:] = a if isinstance(out, array.array) and out.typecode == "f" else a.tolist()
    def foreach_set(self, x):
        a = array.array("f", x.astype("float32").tobytes() if hasattr(x, "astype") else [float(q) for q in x])
        if len(a) != len(self):
            raise TypeError(f"foreach_set: {len(self)} numbers needed, not {len(a)}")
        self.m._store(a)
class Image(ID):
    _kind, _where = "images", "images"
    size = property(lambda s: (s._d["w"], s._d["h"]))
    type = property(lambda s: "IMAGE")
    source = property(lambda s: "FILE" if s._d["path"] else "GENERATED", lambda s, x: None)
    is_float = property(lambda s: bool(s._d["hdr"]))
    channels, depth, has_data, is_dirty = 4, 32, True, False
    packed_file = property(lambda s: s)
    filepath = property(lambda s: s._d["path"], lambda s, x: (s._d.__setitem__("path", x), s._touch())[0])
    filepath_raw = filepath
    def filepath_from_user(self, *a): return bpy.path.abspath(self.filepath)
    pixels = property(lambda s: Pixels(s), lambda s, x: Pixels(s).foreach_set(x))
    _quiet = frozenset(("file_format", "alpha_mode", "use_view_as_render", "generated_type", "generated_color"))
    _dead = {"file_format": "PNG", "alpha_mode": "STRAIGHT", "generated_type": "BLANK", "generated_color": (0, 0, 0, 1), "render_slots": None}
    @property
    def colorspace_settings(self):
        me = self
        class C(Bl):
            def _p(s, x):
                me._keep()["cs"] = x
                for kind in S.raw["materials"]:
                    for n in kind["nodes"]:
                        if n["img"] == me._id and n["type"] == "ShaderNodeTexImage":
                            n["p"][3] = float(x in ("Non-Color", "Raw", "Non-Colour Data"))
                            S.touch("materials", kind["id"])
            name = property(lambda s: me._keep().get("cs", "Linear Rec.709" if me.is_float else "sRGB"), _p)
        return C()
    def _floats(self):
        k = self._keep()
        if "px" not in k:
            S.flush()
            r = link.call("image_get", {"id": self._id})
            w = r["w"] * 4
            if "px" in r:
                a = array.array("f", base64.b64decode(r["px"]))
            else:
                t = [i / 255 for i in range(256)]
                a = array.array("f", [t[b] for b in base64.b64decode(r["px8"])])
            k["px"] = array.array("f")
            for y in range(r["h"] - 1, -1, -1):
                k["px"].extend(a[y * w:(y + 1) * w])
        return k["px"]
    def _bytes(self, a=None):
        w, h = self.size
        a = self._floats() if a is None else a
        try:
            import numpy as np
            b = (np.clip(np.nan_to_num(np.frombuffer(a, dtype=np.float32)), 0, 1) * 255 + 0.5).astype(np.uint8).tobytes()
        except ImportError:
            b = bytes(0 if q <= 0 or q != q else 255 if q >= 1 else int(q * 255 + 0.5) for q in a)
        return b"".join(b[y * w * 4:(y + 1) * w * 4] for y in range(h - 1, -1, -1))
    def _store(self, a):
        w, h = self.size
        self._keep()["px"] = a
        if self.is_float:
            a = [q for y in range(h - 1, -1, -1) for q in a[y * w * 4:(y + 1) * w * 4]]
            self._d["file"] = b64(hdr_bytes(w, h, a))
        else:
            self._d["file"] = b64(png_bytes(w, h, self._bytes(a)))
        self._touch()
    def _write(self, path, q=None):
        w, h = self.size
        path = bpy.path.abspath(path)
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        ext = os.path.splitext(path)[1].lower()
        if ext in (".jpg", ".jpeg", ".exr", ".webp", ".tif", ".tiff"):
            note(f"pictures are written as PNG, also under the name {os.path.basename(path)}")
        with open(path, "wb") as f:
            f.write(hdr_bytes(w, h, [x for y in range(h - 1, -1, -1) for x in self._floats()[y * w * 4:(y + 1) * w * 4]]) if ext == ".hdr" else png_bytes(w, h, self._bytes()))
    def save(self, filepath=None, quality=0, save_copy=False): self._write(filepath or self.filepath)
    def save_render(self, filepath, scene=None, quality=0): self._write(filepath)
    def scale(self, w, h):
        ow, oh = self.size
        a, b = self._floats(), array.array("f")
        for y in range(h):
            y0, y1 = y * oh // h, max((y + 1) * oh // h, y * oh // h + 1)
            for x in range(w):
                x0, x1 = x * ow // w, max((x + 1) * ow // w, x * ow // w + 1)
                sy, sx = max(1, (y1 - y0) // 3), max(1, (x1 - x0) // 3)
                p = [(j * ow + i) * 4 for j in range(y0, y1, sy) for i in range(x0, x1, sx)]
                b.extend([sum(a[q + k] for q in p) / len(p) for k in range(4)])
        self._d.update(w=w, h=h)
        self._store(b)
    def copy(self):
        m = _new_image(self.name, *self.size, self.is_float)
        m._store(self._floats()[:])
        return m
    def pack(self, **k): pass
    def unpack(self, **k): pass
    def reload(self): self._keep().pop("px", None)
    def update(self): pass
    def gl_load(self, **k): return 0
    @property
    def users(self): return sum(n["img"] == self._id for m in S.raw["materials"] + [S.raw["world"]] for n in m["nodes"])
class RenderResult(Image):
    """the last render: a picture that is not part of the scene"""
    last = None
    def __init__(self): self.__dict__["_id"] = -7
    _d = property(lambda s: {"name": "Render Result", "path": "", "w": s.last[0], "h": s.last[1], "hdr": 0})
    type = "RENDER_RESULT"
    is_float = False
    def _touch(self): pass
    def _bytes(self, a=None): return self.last[2]
    def _floats(self):
        w, h, b = self.last
        t = [i / 255 for i in range(256)]
        return array.array("f", [t[q] for y in range(h - 1, -1, -1) for q in b[y * w * 4:(y + 1) * w * 4]])
    @property
    def render_slots(self):
        class Slots(list):
            active_index = 0
            def new(s, name="Slot"): s.append(types.SimpleNamespace(name=name))
        return Slots([types.SimpleNamespace(name="Slot 1")])
def _new_image(name, w, h, hdr):
    d = {"id": S.fresh(), "name": _unique(name, {q["name"] for q in S.raw["images"]}), "path": "", "w": int(w), "h": int(h), "hdr": int(hdr)}
    S.raw["images"].append(d)
    S.ix["images"][d["id"]] = d
    return Image(d["id"])

# ── movement ──────────────────────────────────────────────────────────
IPO = ("CONSTANT", "LINEAR", "BEZIER")
def _curves(own, i, path=None): return [f for f in S.raw["fcurves"] if f["own"] == own and f["id"] == i and (path is None or f["path"] == path)]
def _frame(): return S.raw["set"]["frame_current"]
def _path(p): return {"energy": "energy", "shift_x": "shift_x", "dof.focus_distance": "focus_distance", "dof.aperture_fstop": "aperture_fstop"}.get(p, p)
def _reach(o, path):
    for m in re.finditer(r'\["([^"]*)"\]|\[(\d+)\]|\.?([A-Za-z_]\w*)', path):
        o = o[m[1]] if m[1] is not None else o[int(m[2])] if m[2] else getattr(o, m[3])
    return o
def _key(o, own, i, path, index, frame, attr=None):
    v = _reach(o, attr or path)
    if isinstance(v, str) or v is None:
        raise TypeError(f'keyframe_insert: property "{path}" is not animatable here')
    if path.startswith('["'):
        raise TypeError("b3D: custom properties cannot be animated")
    many = hasattr(v, "__len__")
    v = [float(q) for q in v] if many else [float(v)]
    if index >= len(v):
        raise TypeError(f"keyframe_insert() index {index} out of range")
    frame = float(_frame() if frame is None else frame)
    for k in ([index] if many and index >= 0 else range(len(v))):
        f = next((q for q in _curves(own, i, _path(path)) if q["idx"] == k), None)
        if f is None:
            f = {"own": own, "id": i, "idx": k, "cyclic": 0, "path": _path(path), "k": []}
            S.raw["fcurves"].append(f)
        f["k"] = sorted([q for q in f["k"] if abs(q[0] - frame) > 1e-6] + [[frame, v[k], IPO.index(bpy.context.preferences.edit.keyframe_new_interpolation_type)]])
    S.touch_top("fcurves")
    return True
def _unkey(own, i, path, index, frame):
    frame = float(_frame() if frame is None else frame)
    for f in _curves(own, i, _path(path)):
        if index < 0 or f["idx"] == index:
            f["k"] = [q for q in f["k"] if abs(q[0] - frame) > 1e-6]
    S.raw["fcurves"] = [f for f in S.raw["fcurves"] if f["k"]]
    S.touch_top("fcurves")
    return True
class Keyframe(Bl):
    def __init__(self, k): self.__dict__["_k"] = k
    def _pc(self, v): self._k[0:2] = [float(v[0]), float(v[1])]; S.touch_top("fcurves")
    co = property(lambda s: Vector(s._k[0:2])._bind(s._pc), _pc)
    co_ui = co
    def _pi(self, x):
        if x not in IPO:
            note(f"the interpolation {x} becomes BEZIER")
            x = "BEZIER"
        self._k[2] = IPO.index(x)
        S.touch_top("fcurves")
    interpolation = property(lambda s: IPO[s._k[2]], _pi)
    _quiet = frozenset(("handle_left_type", "handle_right_type", "handle_left", "handle_right", "easing", "select_control_point"))
    _dead = {"handle_left_type": "AUTO_CLAMPED", "handle_right_type": "AUTO_CLAMPED", "easing": "AUTO", "select_control_point": False}
class KeyList(Coll):
    def __init__(self, f): self.__dict__["_f"] = f
    def _l(self): return [Keyframe(k) for k in self._f["k"]]
    def insert(self, frame, value, options=set(), keyframe_type="KEYFRAME"):
        k = [float(frame), float(value), 2]
        self._f["k"] = sorted([q for q in self._f["k"] if abs(q[0] - k[0]) > 1e-6] + [k])
        S.touch_top("fcurves")
        return Keyframe(k)
    def add(self, count=1): self._f["k"] += [[0.0, 0.0, 2] for _ in range(count)]; S.touch_top("fcurves")
    def remove(self, k, fast=False): self._f["k"].remove(k._k); S.touch_top("fcurves")
class FCurve(Bl):
    def __init__(self, f): self.__dict__["_f"] = f
    data_path = property(lambda s: s._f["path"])
    array_index = property(lambda s: s._f["idx"])
    keyframe_points = property(lambda s: KeyList(s._f))
    def range(self): return Vector((self._f["k"][0][0], self._f["k"][-1][0]))
    def update(self): self._f["k"].sort(); S.touch_top("fcurves")
    @property
    def modifiers(self):
        f = self._f
        class M(Coll):
            def _l(s): return [types.SimpleNamespace(type="CYCLES", name="Cycles")] if f["cyclic"] else []
            def new(s, type):
                if type != "CYCLES":
                    raise TypeError("b3D knows only the CYCLES modifier for curves")
                f["cyclic"] = 1
                S.touch_top("fcurves")
                return types.SimpleNamespace(type=type, mode_before="REPEAT", mode_after="REPEAT")
            def remove(s, m): f["cyclic"] = 0; S.touch_top("fcurves")
        return M(None)
    def evaluate(self, t):
        k = self._f["k"]
        if t <= k[0][0]: return k[0][1]
        if t >= k[-1][0]: return k[-1][1]
        i = max(j for j in range(len(k)) if k[j][0] <= t)
        a, b = k[i], k[i + 1]
        u = (t - a[0]) / (b[0] - a[0])
        return a[1] if a[2] == 0 else a[1] + (b[1] - a[1]) * (u if a[2] == 1 else u * u * (3 - 2 * u))
    _quiet = frozenset(("extrapolation", "color", "color_mode", "group", "select", "hide"))
class FCurveList(Coll):
    def __init__(self, a): self.__dict__["_a"] = a
    def _l(self): return [FCurve(f) for f in self._a.curves()]
    def find(self, data_path, index=0): return next((f for f in self._l() if f.data_path == data_path and f.array_index == index), None)
    def new(self, data_path, index=0, action_group=""):
        f = {"own": self._a._w[0], "id": self._a._w[1], "idx": index, "cyclic": 0, "path": _path(data_path), "k": []}
        S.raw["fcurves"].append(f)
        S.touch_top("fcurves")
        return FCurve(f)
    def remove(self, f): S.raw["fcurves"].remove(f._f); S.touch_top("fcurves")
class AnimData(Bl):
    def __init__(self, o): self.__dict__.update(_o=o, _w=o._anim()); o._keep()["anim"] = o._keep().get("anim", False)
    def curves(self): return _curves(*self._w)
    def drop(self): S.raw["fcurves"] = [f for f in S.raw["fcurves"] if (f["own"], f["id"]) != self._w]; S.touch_top("fcurves")
    @property
    def action(self):
        return Action(self) if self.curves() or self._o._keep().get("anim") else None
    @action.setter
    def action(self, a):
        if a is None:
            return self.drop()
        self._o._keep()["anim"] = True
        if a._a is None:
            a.__dict__["_a"] = self
        elif a._a._w != self._w:
            for f in a._a.curves():
                S.raw["fcurves"].append(dict(f, own=self._w[0], id=self._w[1], k=[list(k) for k in f["k"]]))
            S.touch_top("fcurves")
    drivers, nla_tracks = [], []
    use_nla = property(lambda s: False, lambda s, x: None)
class Action(Bl):
    def __init__(self, a, name=None): self.__dict__.update(_a=a, _nm=name)
    name = property(lambda s: s._nm or s._a._o.name + "Action", lambda s, x: s.__dict__.__setitem__("_nm", x))
    @property
    def fcurves(self):
        if self._a is None:
            raise RuntimeError("b3D: give the action to an object first (animation_data.action = ...)")
        return FCurveList(self._a)
    frame_range = property(lambda s: Vector((min((f["k"][0][0] for f in s._a.curves() if f["k"]), default=0), max((f["k"][-1][0] for f in s._a.curves() if f["k"]), default=0))))
    use_fake_user = property(lambda s: False, lambda s, x: None)

# ── the scene and its settings ────────────────────────────────────────
class Setting(Bl):
    _d = property(lambda s: S.raw["set"])
    def _touch(self): S.touch_top("set")
    def _keep(self): return S.local.setdefault((type(self).__name__, 0), {})
class ImageSettings(Setting):
    _dead = {"file_format": "PNG", "color_mode": "RGBA", "color_depth": "8", "quality": 90, "compression": 15, "media_type": "IMAGE"}
    @property
    def file_format(self): return self._keep().get("ff", "PNG")
    @file_format.setter
    def file_format(self, x):
        if x not in ("PNG", "JPEG"):
            raise TypeError(f'enum "{x}" not found in (\'PNG\', \'JPEG\'); b3D writes pictures and numbered pictures')
        self._keep()["ff"] = x
class RenderSettings(Setting):
    resolution_x, resolution_y, resolution_percentage, fps = num("resolution_x", True, 4, 16384), num("resolution_y", True, 4, 16384), num("resolution_percentage", True, 1, 1000), num("fps", True, 1, 1000)
    film_transparent = flag("film_transparent")
    def _pe(s, x):
        k = {"CYCLES": 0, "BLENDER_EEVEE": 1, "BLENDER_EEVEE_NEXT": 1, "BLENDER_WORKBENCH": 2}
        if x not in k:
            raise TypeError(f'bpy_struct: item.attr = val: enum "{x}" not found in (\'BLENDER_EEVEE_NEXT\', \'BLENDER_WORKBENCH\', \'CYCLES\')')
        s._d["engine"] = k[x]
        s._touch()
    engine = property(lambda s: ("CYCLES", "BLENDER_EEVEE_NEXT", "BLENDER_WORKBENCH")[s._d["engine"]], _pe)
    filepath = property(lambda s: s._d["path"], lambda s, x: (s._d.__setitem__("path", str(x)), s._touch())[0])
    image_settings = property(lambda s: ImageSettings())
    _dead = {"fps_base": 1.0, "pixel_aspect_x": 1.0, "pixel_aspect_y": 1.0, "use_border": False, "use_motion_blur": False, "use_sequencer": True, "use_file_extension": True, "use_overwrite": True, "use_stamp": False, "use_compositing": True, "threads": 0, "threads_mode": "AUTO", "use_persistent_data": False, "film_filter_size": 1.5, "use_simplify": False, "ffmpeg": lambda: Loose({}, "FFmpegSettings"), "border_min_x": 0.0, "border_max_x": 1.0, "border_min_y": 0.0, "border_max_y": 1.0}
    _quiet = frozenset(("use_file_extension", "threads", "threads_mode", "use_persistent_data", "use_stamp"))
    def frame_path(self, frame=1, **k): return _frame_name(self.filepath, frame)
    is_movie_format = False
class Cycles(Setting):
    samples, max_bounces, use_denoising = num("samples", True, 1, 65536), num("bounces", True, 0, 64), flag("denoise")
    device = property(lambda s: S.local.get("device", "GPU"), lambda s, x: s._dev(x))      # GPU: with the card if there is one that can
    def _dev(self, x):
        if x not in ("CPU", "GPU"):
            raise TypeError(f'enum "{x}" not found in (\'CPU\', \'GPU\')')
        S.local["device"] = x
        S.op("device", name=x)
    _dead = {"time_limit": 0.0, "use_adaptive_sampling": True, "adaptive_threshold": 0.01, "preview_samples": 32, "denoiser": "OPENIMAGEDENOISE", "caustics_reflective": True, "caustics_refractive": True, "sample_clamp_indirect": 10.0, "sample_clamp_direct": 0.0, "diffuse_bounces": 4, "glossy_bounces": 4, "transmission_bounces": 12, "transparent_max_bounces": 8, "volume_bounces": 0, "feature_set": "SUPPORTED", "seed": 0, "use_preview_denoising": True, "blur_glossy": 1.0, "film_exposure": 1.0}
    _quiet = frozenset(("denoiser", "feature_set", "use_adaptive_sampling", "adaptive_threshold", "preview_samples", "time_limit", "use_preview_denoising"))
class Eevee(Setting):
    taa_render_samples = num("samples", True, 1, 65536)
    _dead = {"taa_samples": 16, "use_gtao": True, "use_bloom": False, "use_ssr": True, "use_ssr_refraction": True, "use_soft_shadows": True, "use_raytracing": True, "use_shadows": True, "gtao_distance": 0.2, "bloom_intensity": 0.05, "bloom_threshold": 0.8, "bloom_radius": 6.5, "shadow_cube_size": "512", "shadow_cascade_size": "1024", "ray_tracing_method": "SCREEN", "ray_tracing_options": lambda: Loose({}, "RaytraceEEVEE")}
    _quiet = frozenset(("use_gtao", "use_ssr", "use_ssr_refraction", "use_soft_shadows", "use_raytracing", "use_shadows", "taa_samples", "gtao_distance", "shadow_cube_size", "shadow_cascade_size", "ray_tracing_method"))
class ViewSettings(Setting):
    def _pv(s, x):
        k = {"Standard": 0, "AgX": 1, "Filmic": 2, "Raw": 0, "Khronos PBR Neutral": 0, "Filmic Log": 2}
        if x not in k:
            raise TypeError(f'enum "{x}" not found in (\'Standard\', \'AgX\', \'Filmic\')')
        s._d["view_transform"] = k[x]
        s._touch()
    view_transform = property(lambda s: ("Standard", "AgX", "Filmic")[s._d["view_transform"]], _pv)
    exposure, gamma = num("exposure"), num("gamma")
    _dead = {"look": "None", "use_curve_mapping": False}
class ToolSettings(Setting):
    _dead = {"use_snap": False, "use_proportional_edit": False, "transform_pivot_point": "MEDIAN_POINT", "use_keyframe_insert_auto": False, "use_mesh_automerge": False}
    _quiet = frozenset(_dead)
    mesh_select_mode = property(lambda s: tuple(i == S.sel for i in range(3)), lambda s, x: setattr(S, "sel", max((i for i in range(3) if x[i]), default=0)))
S.sel = 0
class Cursor(Bl):
    _d = property(lambda s: S.raw)
    def _touch(self): S.touch_top("cursor")
    location = vec("cursor")
    _dead = {"rotation_euler": Euler, "rotation_mode": "XYZ"}
    matrix = property(lambda s: Matrix.Translation(s.location))
class SceneObjects(Coll):
    def _l(self): return [Object(q["id"]) for q in S.raw["objects"] if q["collection"] >= 0]
    def __init__(self): pass
    active = property(lambda s: bpy.context.active_object, lambda s, o: bpy.context.view_layer.objects._pa(o))
    def link(self, o): raise AttributeError("'bpy_prop_collection' object has no attribute 'link'; use scene.collection.objects.link")
class Scene(ID):
    _kind, _where, _own = "scene", "scenes", O_SCENE
    def __init__(self): self.__dict__["_id"] = 0
    _d = property(lambda s: S.raw)
    def _touch(self): S.touch_top("extra"), S.touch_top("name")
    def _others(self): return []
    objects = property(lambda s: SceneObjects())
    collection = property(lambda s: Collection(0))
    render, cycles, eevee = property(lambda s: RenderSettings()), property(lambda s: Cycles()), property(lambda s: Eevee())
    view_settings, tool_settings, cursor = property(lambda s: ViewSettings()), property(lambda s: ToolSettings()), property(lambda s: Cursor())
    def _set(k): return property(lambda s: S.raw["set"][k], lambda s, x: (S.raw["set"].__setitem__(k, int(x)), S.touch_top("set"))[0])
    frame_start, frame_end = _set("frame_start"), _set("frame_end")
    frame_current = property(lambda s: S.raw["set"]["frame_current"], lambda s, x: s.frame_set(int(x)))
    frame_float = frame_current
    def frame_set(self, frame, subframe=0.0): S.op("frame_set", frame=frame + subframe)
    camera = property(lambda s: _obj(S.raw["camera"]), lambda s, o: (S.raw.__setitem__("camera", o._id if o else 0), S.touch_top("camera"))[0])
    world = property(lambda s: World(0), lambda s, w: None if w else note("the scene keeps its world; make its background black instead"))
    view_layers = property(lambda s: Coll(lambda: [ViewLayer()]))
    timeline_markers = property(lambda s: Coll(lambda: []))
    keying_sets = property(lambda s: Coll(lambda: []))
    _quiet = frozenset(("frame_step", "use_preview_range", "use_gravity", "gravity"))
    _dead = {"unit_settings": lambda: S.local.setdefault("units", Units()), "display_settings": lambda: Loose({"display_device": "sRGB"}, "DisplaySettings"), "display": lambda: Loose({"shading": Loose({}, "View3DShading")}, "SceneDisplay"), "frame_step": 1, "use_preview_range": False, "use_nodes": False, "node_tree": None, "compositing_node_group": None, "rigidbody_world": None, "sequence_editor": None, "gravity": lambda: Vector((0, 0, -9.81)), "sequencer_colorspace_settings": None, "animation_data": None, "use_gravity": True, "safe_areas": None}
    def ray_cast(self, depsgraph, origin, direction, distance=1e30):
        S.flush()
        r = link.call("ray_cast", {"origin": list(origin), "direction": list(direction), "distance": distance})
        o = _obj(r["id"])
        return (True, Vector(r["location"]), Vector(r["normal"]), r["face"], o, o.matrix_world) if o else (False, Vector(), Vector(), -1, None, Matrix())
    def statistics(self, vl=None): return ""
class Units(Bl):
    _quiet = frozenset(("system", "scale_length", "length_unit", "mass_unit", "time_unit", "system_rotation", "use_separate"))
    _dead = {"system": "METRIC", "scale_length": 1.0, "length_unit": "METERS", "mass_unit": "KILOGRAMS", "time_unit": "SECONDS", "system_rotation": "DEGREES"}
class LayerObjects(SceneObjects):
    def _pa(self, o):
        S.raw["active"] = o._id if o else 0
        S.touch_top("active")
    active = property(lambda s: _obj(S.raw["active"]), _pa)
    selected = property(lambda s: [o for o in s if o.select_get()])
class ViewLayer(Bl):
    name = "ViewLayer"
    objects = property(lambda s: LayerObjects())
    layer_collection = property(lambda s: LayerCollection(Collection(0)))
    @property
    def active_layer_collection(self): return LayerCollection(Collection(S.raw["coll"]))
    @active_layer_collection.setter
    def active_layer_collection(self, l): S.raw["coll"] = l.collection._id; S.touch_top("coll")
    def update(self): S.sync()
    depsgraph = property(lambda s: Depsgraph())
    _quiet = frozenset(("use_pass_combined", "use_pass_z", "use_pass_normal", "use_pass_mist", "use_pass_ambient_occlusion"))
    _dead = {"cycles": lambda: Loose({}, "CyclesRenderLayerSettings"), "eevee": lambda: Loose({}, "EeveeViewLayer")}
class Depsgraph(Bl):
    def __init__(self): S.sync()
    def update(self): S.sync()
    scene = scene_eval = property(lambda s: bpy.context.scene)
    view_layer = property(lambda s: ViewLayer())
    objects = property(lambda s: Coll(lambda: [Evaluated(q["id"]) for q in S.raw["objects"] if q["collection"] >= 0]))
    object_instances = property(lambda s: [types.SimpleNamespace(object=o, instance_object=None, is_instance=False, parent=None, matrix_world=o.matrix_world, random_id=o._id, show_self=True) for o in s.objects if o.visible_get()])
    mode, updates = "VIEWPORT", []
    def id_eval_get(self, i): return i.evaluated_get(self) if isinstance(i, Object) else i

# ── bpy.data ──────────────────────────────────────────────────────────
class DataList(Coll):
    def __init__(self, kind, cls, test=None): self.__dict__.update(_k=kind, _c=cls, _t=test)
    def _l(self): return [_data(q["id"]) if self._k == "data" else self._c(q["id"]) for q in S.raw[self._k] if self._t is None or q["kind"] in self._t]
    def remove(self, x, do_unlink=True, do_id_user=True, do_ui_user=True):
        x._d
        i, k = x._id, x._kind
        S.raw[k].remove(S.ix[k].pop(i))
        S.dead[k].append(i)
        S.stale = True
        S.dirty.discard((k, i))
        S.local.pop((k, i), None)
        if k == "objects":
            for q in S.raw[k]:
                if q["parent"] == i:
                    q["parent"] = 0
            for a in ("active", "camera"):
                if S.raw[a] == i:
                    S.raw[a] = 0
            S.raw["fcurves"] = [f for f in S.raw["fcurves"] if (f["own"], f["id"]) != (O_OBJ, i)]
        elif k == "data":
            S.mesh.pop(i, None)
            for q in [q for q in S.raw["objects"] if q["data"] == i]:
                self.remove(Object(q["id"]))
        elif k == "materials":
            for q in S.raw["data"]:
                q["materials"] = [0 if m == i else m for m in q["materials"]]
        elif k == "collections":
            for q in S.raw["objects"]:
                if q["collection"] == i:
                    q["collection"] = -1
                    S.touch("objects", q["id"])
            if S.raw["coll"] == i:
                S.raw["coll"] = 0
    def _put(self, d):
        d["id"] = S.fresh()
        d["name"] = _unique(d["name"], {q["name"] for q in S.raw[self._k] if q.get("kind") == d.get("kind")})
        S.raw[self._k].append(d)
        S.ix[self._k][d["id"]] = d
        S.touch(self._k, d["id"])
        return _data(d["id"]) if self._k == "data" else self._c(d["id"])
    def tag(self, x): pass
class Objects(DataList):
    def new(self, name, object_data): return self._put({"name": name, "location": [0.0] * 3, "rotation_euler": [0.0] * 3, "rotation_quaternion": [1.0, 0.0, 0.0, 0.0], "scale": [1.0] * 3, "color": [1.0] * 4, "rotation_mode": 0, "hide_viewport": 0, "hide_render": 0, "select": 0, "display": 0, "data": object_data._id if object_data else 0, "parent": 0, "collection": -1, "pinv": [1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0, 0], "modifiers": [], "constraints": []})
class Meshes(DataList):
    def new(self, name):
        m = self._put({"name": name, "kind": "MESH", "materials": [], "counts": [0, 0, 0]})
        S.mesh[m._id] = Geo()
        S.mesh[m._id].changed = True
        return m
    def new_from_object(self, o, preserve_all_data_layers=False, depsgraph=None):
        t = o.evaluated_get(depsgraph).to_mesh() if depsgraph or o.type != "MESH" else o.data
        m = self.new(o.name)
        m._g.set(t._g)
        m._d["materials"] = list(t._d["materials"])
        m._chg()
        return m
class Lights(DataList):
    def new(self, name, type):
        d = {"name": name, "kind": "LIGHT", "materials": [], "type": 0, "color": [1.0] * 3, "energy": 1.0 if type == "SUN" else 10.0, "shadow_soft_size": 0.0 if False else 0.25, "spot_size": math.pi / 4, "spot_blend": 0.15, "size": 0.25, "size_y": 0.25, "angle": 0.00918, "shape": 0}
        l = self._put(d)
        l.type = type
        return l
class Cameras(DataList):
    def new(self, name): return self._put({"name": name, "kind": "CAMERA", "materials": [], "ortho": 0, "lens": 50.0, "sensor_width": 36.0, "ortho_scale": 6.0, "clip_start": 0.1, "clip_end": 1000.0, "shift": [0.0, 0.0], "use_dof": 0, "focus_object": 0, "focus_distance": 10.0, "aperture_fstop": 2.8})
class Curves(DataList):
    def new(self, name, type):
        if type not in ("CURVE", "FONT"):
            raise TypeError(f'enum "{type}" is not supported by b3D (CURVE, FONT)')
        d = {"name": name, "kind": type, "materials": [], "dim3": 0, "resolution_u": 12, "bevel_resolution": 4, "use_fill_caps": 0, "align": 0, "extrude": 0.0, "bevel_depth": 0.0, "size": 1.0, "offset": 0.0}
        d.update({"text": "Text"} if type == "FONT" else {"splines": []})
        return self._put(d)
class Materials(DataList):
    def new(self, name):
        m = self._put({"name": name, "blend": 0, "diffuse_color": [0.8, 0.8, 0.8, 1.0], "nodes": []})
        a, b = m.node_tree.nodes.new("ShaderNodeBsdfPrincipled"), m.node_tree.nodes.new("ShaderNodeOutputMaterial")
        a.location, b.location = (10, 300), (300, 300)
        m.node_tree.links.new(a.outputs[0], b.inputs[0])
        return m
    def create_gpencil_data(self, m): raise RuntimeError("b3D does not support grease pencil")
class Images(DataList):
    def _l(self): return DataList._l(self) + ([RenderResult()] if RenderResult.last else [])
    def new(self, name, width, height, alpha=False, float_buffer=False, stereo3d=False, is_data=False, tiled=False):
        m = _new_image(name, width, height, float_buffer)
        m._store(array.array("f", [0.0, 0.0, 0.0, 1.0] * (int(width) * int(height))))
        if is_data:
            m._keep()["cs"] = "Non-Color"
        return m
    def load(self, filepath, check_existing=False):
        p = bpy.path.abspath(filepath)
        if not os.path.isfile(p):
            raise RuntimeError(f"Error: Cannot read '{p}': No such file or directory")
        if check_existing:
            for m in self._l():
                if m.filepath in (filepath, p):
                    return m
        with open(p, "rb") as f:
            raw = f.read()
        i = S.fresh()
        S.flush()
        link.call("apply", {"next": i, "images": [{"id": i, "name": _unique(os.path.basename(p), {q["name"] for q in S.raw["images"]}), "path": p, "file": b64(raw)}]})
        S.pull()
        if i not in S.ix["images"]:
            raise RuntimeError(f"Error: '{p}' is not a picture that b3D can read (PNG, JPEG, HDR, BMP, TGA)")
        return Image(i)
class Collections(DataList):
    def new(self, name): return self._put({"name": name, "parent": -1, "hide_viewport": 0, "hide_render": 0})
class Worlds(Coll):
    def __init__(self): pass
    def _l(self): return [World(0)]
    def new(self, name):
        note("a scene has one world here; it is used and gets the name")
        w = World(0)
        w.name = name
        return w
    def remove(self, w, **k): pass
class Texture(Bl):
    """a pattern for the displace modifier"""
    _quiet = frozenset(("noise_basis", "noise_type", "intensity", "contrast", "cloud_type"))
    def __init__(self, name, type): self.__dict__.update(name=name, _t=type, _s=0.25, _dp=2, _users=[])
    def _send(self):
        for m in self._users:
            m.texture_type = self._t if self._t in ("CLOUDS", "VORONOI", "WOOD", "MARBLE", "MUSGRAVE", "STUCCI") else "CLOUDS"
            m.texture_size, m.texture_depth = self._s, self._dp
    def _q(k): return property(lambda s: s.__dict__[k], lambda s, x: (s.__dict__.__setitem__(k, x), s._send())[0])
    type, noise_scale, noise_depth = _q("_t"), _q("_s"), _q("_dp")
class Textures(Coll):
    def __init__(self): pass
    def _l(self): return S.local.setdefault("textures", [])
    def new(self, name, type): t = Texture(_unique(name, {q.name for q in self._l()}), type); self._l().append(t); return t
    def remove(self, t, **k): self._l().remove(t)
class Actions(Coll):
    def __init__(self): pass
    def _l(self):
        r = {(f["own"], f["id"]) for f in S.raw["fcurves"]}
        return [Action(AnimData(o)) for o in [*bpy.data.objects, *bpy.data.materials, *(_data(q["id"]) for q in S.raw["data"]), World(0)] if o._anim() in r]
    def new(self, name): return Action(None, name)
    def remove(self, a, **k):
        if a._a:
            a._a.drop()
class Nothing(Coll):
    """something that b3D does not have"""
    def __init__(self, what): self.__dict__["_w"] = what
    def _l(self): return []
    def new(self, *a, **k): raise RuntimeError(f"b3D does not support {self._w}")
    load = new
class Data(Bl):
    objects = property(lambda s: Objects("objects", Object))
    meshes = property(lambda s: Meshes("data", Mesh, ("MESH",)))
    lights = property(lambda s: Lights("data", Light, ("LIGHT",)))
    cameras = property(lambda s: Cameras("data", Camera, ("CAMERA",)))
    curves = property(lambda s: Curves("data", Curve, ("CURVE", "FONT")))
    materials = property(lambda s: Materials("materials", Material))
    images = property(lambda s: Images("images", Image))
    collections = property(lambda s: Collections("collections", Collection))
    worlds, textures, actions = property(lambda s: Worlds()), property(lambda s: Textures()), property(lambda s: Actions())
    scenes = property(lambda s: Coll(lambda: [Scene()]))
    screens = property(lambda s: Coll(lambda: [Screen()]))
    window_managers = property(lambda s: Coll(lambda: [WM()]))
    fonts = property(lambda s: Nothing("other fonts"))
    filepath = property(lambda s: S.raw["filepath"])
    is_saved = property(lambda s: bool(S.raw["filepath"]))
    is_dirty, use_autopack, version = True, False, VERSION
    def orphans_purge(self, do_local_ids=True, do_linked_ids=True, do_recursive=False): n = len(S.raw["data"]) + len(S.raw["materials"]); S.op("purge"); return n - len(S.raw["data"]) - len(S.raw["materials"])
    def batch_remove(self, ids):
        for i in list(ids):
            DataList(i._kind, type(i)).remove(i)
    def user_map(self, **k): return {}
for _n, _w in (("armatures", "armatures"), ("node_groups", "node groups"), ("metaballs", "metaballs"), ("lattices", "lattices"), ("particles", "particles"), ("grease_pencils", "grease pencil"), ("speakers", "speakers"), ("sounds", "sounds"), ("movieclips", "movie clips"), ("volumes", "volumes"), ("libraries", ".blend libraries"), ("brushes", "brushes"), ("texts", "text blocks"), ("shape_keys", "shape keys"), ("hair_curves", "hair curves"), ("pointclouds", "point clouds"), ("linestyles", "line styles"), ("masks", "masks"), ("workspaces", "workspaces"), ("lightprobes", "light probes"), ("palettes", "palettes")):
    setattr(Data, _n, Nothing(_w))

# ── context ───────────────────────────────────────────────────────────
class Shading(Setting):
    _dead = {"light": "STUDIO", "color_type": "MATERIAL", "show_xray": False, "xray_alpha": 0.5, "show_shadows": False, "show_cavity": False, "background_type": "THEME", "use_scene_lights": False, "use_scene_world": False, "studio_light": "Default", "show_object_outline": True, "wireframe_color_type": "THEME", "single_color": lambda: Color((0.8, 0.8, 0.8)), "background_color": lambda: Color((0.05, 0.05, 0.05))}
    _quiet = frozenset(_dead)
    type = property(lambda s: s._keep().get("type", "SOLID"), lambda s, x: s._put(x))
    def _put(self, x):
        if x not in ("WIREFRAME", "SOLID", "MATERIAL", "RENDERED"):
            raise TypeError(f'enum "{x}" not found in (\'WIREFRAME\', \'SOLID\', \'MATERIAL\', \'RENDERED\')')
        self._keep()["type"] = x
        link.call("ui", {"shading": x})
class Overlay(Setting):
    _dead = {"show_overlays": True, "show_floor": True, "show_axis_x": True, "show_axis_y": True, "show_axis_z": False, "show_cursor": True, "show_extras": True, "show_relationship_lines": True, "show_wireframes": False, "wireframe_threshold": 1.0, "show_bones": True, "show_text": True, "show_stats": False, "show_outline_selected": True, "show_object_origins": True, "show_face_orientation": False}
    _quiet = frozenset(_dead)
def _view(): return link.call("ui", {"get": 1}) or {}
class Region3D(Setting):
    """the view of the window"""
    def _v(self):
        v = _view()
        return {"eye": v.get("eye") or [0.68, -0.32, 0.65, 7.36, 0.73, 0.31, -0.61, -6.93, 0, 0.89, 0.45, 4.96], "half": v.get("half") or [0.6, 0.4], "ortho": v.get("ortho", 0), "target": v.get("target") or [0.0, 0.0, 0.0], "dist": v.get("dist", 11.0), "cam": v.get("cam", 0)}
    def _m(self): e = self._v()["eye"]; return Matrix([e[0:4], e[4:8], e[8:12], (0, 0, 0, 1)])
    view_matrix = property(lambda s: s._m().inverted_safe(), lambda s, m: s._send(m.inverted_safe()))
    @property
    def window_matrix(self):
        v = self._v()
        w, h = v["half"][:2]
        n, f = 0.01, 1000.0
        if v["ortho"]:
            return Matrix(((1 / w, 0, 0, 0), (0, 1 / h, 0, 0), (0, 0, -2 / (f - n), -(f + n) / (f - n)), (0, 0, 0, 1)))
        return Matrix(((1 / w, 0, 0, 0), (0, 1 / h, 0, 0), (0, 0, (f + n) / (n - f), 2 * f * n / (n - f)), (0, 0, -1, 0)))
    perspective_matrix = property(lambda s: s.window_matrix @ s.view_matrix)
    view_location = property(lambda s: Vector(s._v()["target"])._bind(lambda v: setattr(s, "view_location", v)), lambda s, v: s._send(None, target=list(v)))
    view_distance = property(lambda s: s._v()["dist"], lambda s, x: s._send(None, dist=float(x)))
    view_rotation = property(lambda s: s._m().to_quaternion(), lambda s, q: s._send(q.to_matrix().to_4x4(), turn=1))
    view_perspective = property(lambda s: "CAMERA" if s._v()["cam"] else "ORTHO" if s._v()["ortho"] else "PERSP", lambda s, x: link.call("ui", {"persp": x}))
    is_perspective = property(lambda s: not s._v()["ortho"])
    def _send(self, m, **k): link.call("ui", dict(k, **({"eye": [q for r in m._r[:3] for q in r]} if m else {})))
    def update(self): pass
class Space(Setting):
    type = "VIEW_3D"
    shading, overlay, region_3d = property(lambda s: Shading()), property(lambda s: Overlay()), property(lambda s: Region3D())
    camera = property(lambda s: bpy.context.scene.camera)
    _dead = {"lens": 50.0, "clip_start": 0.01, "clip_end": 1000.0, "show_gizmo": True, "show_region_ui": False, "local_view": None}
    _quiet = frozenset(_dead)
    cursor_location = property(lambda s: Cursor().location)
class Region(Bl):
    type = "WINDOW"
    width, height = property(lambda s: (_view().get("size") or [960, 540])[0]), property(lambda s: (_view().get("size") or [960, 540])[1])
    x = y = 0
    def tag_redraw(self): pass
class Area(Bl):
    type = ui_type = "VIEW_3D"
    x = y = 0
    width, height = Region.width, Region.height
    regions = property(lambda s: [Region()])
    @property
    def spaces(self):
        class L(list):
            active = Space()
        return L([Space()])
    def tag_redraw(self): pass
class Screen(Bl):
    name, is_animation_playing = "Layout", False
    areas = property(lambda s: [Area()])
class Window(Bl):
    screen, scene, view_layer = property(lambda s: Screen()), property(lambda s: Scene()), property(lambda s: ViewLayer())
    width, height = Region.width, Region.height
    workspace = types.SimpleNamespace(name="Layout")
class WM(Bl):
    name = "WinMan"
    windows = property(lambda s: [Window()])
    def progress_begin(self, a, b): pass
    def progress_update(self, v): pass
    def progress_end(self): pass
    keyconfigs = None
class Context(Bl):
    scene, view_layer, collection = property(lambda s: Scene()), property(lambda s: ViewLayer()), property(lambda s: Collection(S.raw["coll"]))
    layer_collection = property(lambda s: LayerCollection(Collection(S.raw["coll"])))
    active_object = property(lambda s: s._over.get("active_object") or s._over.get("object") or _obj(S.raw["active"]))
    object = active_object
    _over = {}
    selected_objects = property(lambda s: s._over.get("selected_objects") or [o for o in SceneObjects() if o.select_get()])
    selected_editable_objects = selected_objects
    visible_objects = property(lambda s: [o for o in SceneObjects() if o.visible_get()])
    selectable_objects = editable_objects = visible_objects
    objects_in_mode = property(lambda s: _edited())
    objects_in_mode_unique_data = objects_in_mode
    edit_object = property(lambda s: s.active_object if S.mode == "EDIT" else None)
    active_pose_bone = pose_object = sculpt_object = None
    mode = property(lambda s: "EDIT_MESH" if S.mode == "EDIT" else S.mode)
    window, screen, area, region, space_data, window_manager = property(lambda s: Window()), property(lambda s: Screen()), property(lambda s: Area()), property(lambda s: Region()), property(lambda s: Space()), property(lambda s: WM())
    region_data = property(lambda s: Region3D())
    tool_settings = property(lambda s: ToolSettings())
    blend_data = property(lambda s: bpy.data)
    workspace = Window.workspace
    material = property(lambda s: s.active_object.active_material if s.active_object else None)
    mesh = property(lambda s: s.active_object.data if s.active_object and s.active_object.type == "MESH" else None)
    preferences = types.SimpleNamespace(edit=types.SimpleNamespace(keyframe_new_interpolation_type="BEZIER", undo_steps=32, use_global_undo=True), addons={}, view=types.SimpleNamespace(show_splash=False), filepaths=types.SimpleNamespace(temporary_directory=""), system=types.SimpleNamespace())
    def evaluated_depsgraph_get(self): return Depsgraph()
    view_layer_update = lambda s: S.sync()
    def copy(self): return {}
    @contextlib.contextmanager
    def temp_override(self, **k):
        old = Context._over
        Context._over = dict(old, **{a: b for a, b in k.items() if a in ("active_object", "object", "selected_objects", "selected_editable_objects")})
        keep = (S.raw["active"], [o["id"] for o in S.raw["objects"] if o["select"]])
        try:
            if Context._over:
                a = Context._over.get("active_object") or Context._over.get("object")
                l = Context._over.get("selected_objects") or Context._over.get("selected_editable_objects")
                if a:
                    LayerObjects()._pa(a)
                if l is not None:
                    _select(l)
            yield self
        finally:
            if Context._over and Context._over != old:
                Context._over = old
                if keep[0] in S.ix["objects"]:
                    LayerObjects()._pa(Object(keep[0]))
                _select([Object(i) for i in keep[1] if i in S.ix["objects"]])
            Context._over = old
def _select(l):
    ids = {o._id for o in l}
    for q in S.raw["objects"]:
        x = int(q["id"] in ids)
        if q["select"] != x:
            q["select"] = x
            S.touch("objects", q["id"])
def _edited(): return [o for o in SceneObjects() if o.type == "MESH" and (o == bpy.context.active_object or o.select_get())] if S.mode == "EDIT" else []

# ── bpy.ops ───────────────────────────────────────────────────────────
OPS = {}
def op(*names):
    def d(f):
        for n in names:
            OPS[n] = f
        return f
    return d
class OpFn:
    def __init__(self, name): self.__dict__["n"] = name
    def __call__(self, *a, **k):
        f = OPS.get(self.n)
        if not f:
            g = self.n.split(".")[0]
            near = ", ".join(sorted(q for q in OPS if q.startswith(g + ".")))
            raise AttributeError(f'Calling operator "bpy.ops.{self.n}" error, could not be found in b3D' + (f"; available: {near}" if near else ""))
        c = f.__code__
        names = c.co_varnames[:c.co_argcount + c.co_kwonlyargcount]
        if not c.co_flags & 8:
            for q in [q for q in k if q not in names]:
                if q not in ("enter_editmode", "align", "calc_uvs", "confirm", "release_confirm", "use_keep_transform", "check_existing", "filter_glob", "orient_type", "orient_matrix", "orient_matrix_type", "mirror", "use_proportional_edit", "proportional_edit_falloff", "proportional_size", "use_proportional_connected", "use_proportional_projected", "snap", "isolate_users", "single_user", "report"):
                    note(f"bpy.ops.{self.n}: '{q}' has no effect here")
                del k[q]
        try:
            r = f(**k)
        except EngineError as e:
            raise RuntimeError(f"Error: {e}") from None
        return r if isinstance(r, set) else {"FINISHED"}
    def poll(self, *a, **k): return self.n in OPS
    def idname(self): return self.n
    def get_rna_type(self): return types.SimpleNamespace(identifier=self.n, name=self.n, description=(OPS[self.n].__doc__ or "") if self.n in OPS else "", properties=PropList([types.SimpleNamespace(identifier=q, name=q, type="", description="") for q in OPS[self.n].__code__.co_varnames[:OPS[self.n].__code__.co_argcount]]) if self.n in OPS else PropList())
    def __repr__(self): return f"<bpy.ops.{self.n}>"
class OpGroup:
    def __init__(self, g): self.__dict__["g"] = g
    def __getattr__(self, n):
        if n[:2] == "__":
            raise AttributeError(n)
        return OpFn(f"{self.g}.{n}")
    def __dir__(self): return sorted(q.split(".")[1] for q in OPS if q.startswith(self.g + "."))
class Ops:
    def __getattr__(self, g):
        if g[:2] == "__":
            raise AttributeError(g)
        return OpGroup(g)
    def __dir__(self): return sorted({q.split(".")[0] for q in OPS})

def _need(kind=None):
    o = bpy.context.active_object
    if o is None or (kind and o.type != kind):
        raise RuntimeError("Error: context is incorrect: " + (f"an active {kind.lower()} object is needed" if kind else "there is no active object"))
    return o
def _adder(kind, conv=lambda k: k):
    def f(**k):
        for q in ("enter_editmode", "align", "calc_uvs", "do_unlink"):
            k.pop(q, None)
        k = {a: list(b) if hasattr(b, "__len__") and not isinstance(b, str) else b for a, b in conv(k).items() if b is not None}
        if S.mode == "EDIT":
            into = _need()
            r = S.op("add", type=kind, **k)
            LayerObjects()._pa(into)
            _select([into, Object(r["id"])])
            S.op("join")
        else:
            S.op("add", type=kind, **k)
    return f
def _torus(k):
    if k.pop("mode", "MAJOR_MINOR") == "EXT_INT":
        a, b = k.pop("abso_major_rad", 1.25), k.pop("abso_minor_rad", 0.75)
        k.update(major_radius=(a + b) / 2, minor_radius=(a - b) / 2)
    return k
for _n in ("cube", "plane", "grid", "circle", "uv_sphere", "ico_sphere", "cylinder", "cone", "monkey"):
    OPS[f"mesh.primitive_{_n}_add"] = _adder(_n)
OPS["mesh.primitive_torus_add"] = _adder("torus", _torus)
OPS["mesh.primitive_human_add"] = OPS["object.human_add"] = _adder("human")      # of b3D: character, hair, outfit, pose, face, motion, height, *_color
for _n in ("bezier_curve", "bezier_circle", "nurbs_curve", "nurbs_circle", "nurbs_path"):
    OPS[f"curve.primitive_{_n}_add"] = _adder(_n)
OPS["object.light_add"] = _adder("light", lambda k: {("kind" if a == "type" else a): b for a, b in k.items()})
OPS["object.camera_add"] = _adder("camera", lambda k: {a: b for a, b in k.items() if a != "scale"})
OPS["object.text_add"] = _adder("text", lambda k: {a: b for a, b in k.items() if a not in ("radius",)})
@op("object.empty_add")
def _f(type="PLAIN_AXES", radius=1.0, location=(0, 0, 0), rotation=(0, 0, 0), scale=(1, 1, 1)):
    S.op("add", type="empty", location=list(location), rotation=list(rotation))
    bpy.context.active_object._keep().update(empty_display_type=type, empty_display_size=radius)
@op("object.add")
def _f(type="EMPTY", location=(0, 0, 0), rotation=(0, 0, 0), radius=1.0):
    if type == "EMPTY":
        return OPS["object.empty_add"](location=location, rotation=rotation)
    d = {"MESH": lambda: bpy.data.meshes.new("Mesh"), "CURVE": lambda: bpy.data.curves.new("Curve", "CURVE"), "FONT": lambda: bpy.data.curves.new("Text", "FONT"), "LIGHT": lambda: bpy.data.lights.new("Light", "POINT"), "CAMERA": lambda: bpy.data.cameras.new("Camera")}[type]()
    o = bpy.data.objects.new(d.name, d)
    bpy.context.collection.objects.link(o)
    o.location, o.rotation_euler = location, rotation
    _select([o])
    LayerObjects()._pa(o)
@op("object.armature_add")
def _f(**k): raise RuntimeError("b3D does not support armatures")
@op("object.select_all")
def _f(action="TOGGLE"):
    l = bpy.context.visible_objects
    s = [o for o in l if o.select_get()]
    _select([] if action == "DESELECT" or (action == "TOGGLE" and s) else [o for o in l if not o.select_get()] if action == "INVERT" else l)
@op("object.select_by_type")
def _f(extend=False, type="MESH"): _select([o for o in bpy.context.visible_objects if o.type == type or (extend and o.select_get())])
@op("object.select_pattern")
def _f(pattern="*", case_sensitive=False, extend=True):
    import fnmatch
    _select([o for o in bpy.context.visible_objects if fnmatch.fnmatch(o.name if case_sensitive else o.name.lower(), pattern if case_sensitive else pattern.lower()) or (extend and o.select_get())])
@op("object.select_grouped")
def _f(extend=False, type="CHILDREN_RECURSIVE"):
    o = _need()
    _select({"CHILDREN_RECURSIVE": o.children_recursive, "CHILDREN": o.children, "PARENT": [o.parent] if o.parent else [], "SIBLINGS": [q for q in SceneObjects() if q.parent == o.parent], "TYPE": [q for q in SceneObjects() if q.type == o.type], "COLLECTION": [q for q in SceneObjects() if q._d["collection"] == o._d["collection"]]}[type] + (bpy.context.selected_objects if extend else []))
@op("object.delete", "outliner.delete")
def _f(use_global=False, hierarchy=False):
    s = bpy.context.selected_objects
    if not s:
        return {"CANCELLED"}
    if hierarchy:
        _select(s + [c for o in s for c in o.children_recursive])
    S.op("delete")
@op("object.duplicate", "object.duplicate_move", "object.duplicate_move_linked")
def _f(linked=False, OBJECT_OT_duplicate=None, TRANSFORM_OT_translate=None):
    S.op("duplicate", linked=int(linked or bool((OBJECT_OT_duplicate or {}).get("linked"))))
    if TRANSFORM_OT_translate:
        OPS["transform.translate"](value=TRANSFORM_OT_translate.get("value", (0, 0, 0)))
@op("object.join")
def _f(): S.op("join")
@op("object.shade_smooth", "object.shade_flat", "object.shade_smooth_by_angle", "object.shade_auto_smooth")
def _f(): pass
OPS["object.shade_smooth"] = lambda use_auto_smooth=False, auto_smooth_angle=0.523599, keep_sharp_edges=True: _meshes("shade_auto" if use_auto_smooth else "shade_smooth", angle=auto_smooth_angle)
OPS["object.shade_flat"] = lambda keep_sharp_edges=True: _meshes("shade_flat")
OPS["object.shade_smooth_by_angle"] = lambda angle=0.523599, keep_sharp_edges=True: _meshes("shade_auto", angle=angle)
OPS["object.shade_auto_smooth"] = lambda angle=0.523599: _meshes("shade_auto", angle=angle)
def _meshes(o, **k): S.op(o, **k)
@op("object.mode_set", "object.editmode_toggle")
def _f(mode="EDIT", toggle=False):
    if mode not in ("OBJECT", "EDIT"):
        if mode in ("SCULPT", "VERTEX_PAINT", "WEIGHT_PAINT", "TEXTURE_PAINT", "POSE", "PARTICLE_EDIT"):
            raise RuntimeError(f"Error: {mode} mode cannot be driven by scripts in b3D")
        raise TypeError(f'enum "{mode}" not found in (\'OBJECT\', \'EDIT\')')
    if mode == "EDIT":
        _need()
    S.mode = mode
    for o in _edited():                                     # a face that was picked by its flag brings its corners along
        g, new = o.data._g, set()
        for f in range(g.nf):
            if g.ff[f] & 1:
                new.update(i for i in g.face(f) if not g.vf[i] & 1)
        for e in range(g.ne):
            if g.ef[e] & 1:
                new.update(i for i in g.e[e * 2:e * 2 + 2] if not g.vf[i] & 1)
        for i in new:
            g.vf[i] |= 1
        if new:
            o.data._chg()
OPS["object.editmode_toggle"] = lambda: OPS["object.mode_set"](mode="OBJECT" if S.mode == "EDIT" else "EDIT")
@op("object.transform_apply")
def _f(location=True, rotation=True, scale=True, properties=True): S.op("transform_apply", location=int(location), rotation=int(rotation), scale=int(scale))
for _n, _k in (("location", 0), ("rotation", 1), ("scale", 2)):
    OPS[f"object.{_n}_clear"] = (lambda k: lambda clear_delta=False: S.op("transform_clear", location=int(k == 0), rotation=int(k == 1), scale=int(k == 2)))(_k)
@op("object.origin_set")
def _f(type="GEOMETRY_ORIGIN", center="MEDIAN"): S.op("origin_set", type=type, center=center)
@op("object.parent_set")
def _f(type="OBJECT", keep_transform=False, xmirror=False):
    if type not in ("OBJECT", "FOLLOW", "PATH_CONST"):
        raise RuntimeError(f"Error: parenting of the type {type} is not supported by b3D")
    p = _need()
    S.op("parent_set", parent=p._id, ids=[o._id for o in bpy.context.selected_objects if o != p])
@op("object.parent_no_inverse_set")
def _f(keep_transform=False): p = _need(); S.op("parent_set", parent=p._id, keep=0, ids=[o._id for o in bpy.context.selected_objects if o != p])
@op("object.parent_clear")
def _f(type="CLEAR"): S.op("parent_clear")
@op("object.convert")
def _f(target="MESH", keep_original=False, merge_customdata=True):
    if target != "MESH":
        raise RuntimeError("Error: b3D converts to meshes only")
    if keep_original:
        S.op("duplicate")
    S.op("convert")
@op("object.modifier_add")
def _f(type="SUBSURF"): _need().modifiers.new(type.replace("_", " ").title(), type)
@op("object.modifier_remove")
def _f(modifier="", report=False): o = _need(); o.modifiers.remove(o.modifiers[modifier])
@op("object.modifier_apply")
def _f(modifier="", report=False, merge_customdata=True, single_user=False, all_keyframes=False, use_selected_objects=False): S.op("modifier_apply", id=_need()._id, modifier=modifier)
@op("object.modifier_move_up", "object.modifier_move_down")
def _f(modifier=""): o = _need(); i = o.modifiers.find(modifier); o.modifiers.move(i, max(i - 1, 0))
OPS["object.modifier_move_down"] = lambda modifier="": (lambda o, i: o.modifiers.move(i, i + 1))(_need(), _need().modifiers.find(modifier))
@op("object.modifier_move_to_index")
def _f(modifier="", index=0): o = _need(); o.modifiers.move(o.modifiers.find(modifier), index)
@op("object.subdivision_set")
def _f(level=1, relative=False, ensure_modifier=True):
    for o in bpy.context.selected_objects or [_need()]:
        m = next((q for q in o.modifiers if q.type == "SUBSURF"), None) or o.modifiers.new("Subdivision", "SUBSURF")
        m.levels = m.render_levels = level
@op("object.constraint_add")
def _f(type="TRACK_TO"): _need().constraints.new(type)
@op("object.constraint_add_with_targets")
def _f(type="TRACK_TO"): o = _need(); c = o.constraints.new(type); c.target = next((q for q in bpy.context.selected_objects if q != o), None)
@op("object.track_set")
def _f(type="TRACKTO"):
    t = _need()
    for o in bpy.context.selected_objects:
        if o != t:
            c = o.constraints.new("TRACK_TO" if type == "TRACKTO" else "DAMPED_TRACK")
            c.target, c.track_axis = t, "TRACK_NEGATIVE_Z"
@op("object.material_slot_add")
def _f(): _need().data.materials.append(None)
@op("object.material_slot_remove")
def _f(): o = _need(); o.data.materials.pop(index=min(o.active_material_index, len(o.data.materials) - 1))
@op("object.material_slot_assign")
def _f(): o = _need("MESH"); _medit("material_slot_assign", slot=o.active_material_index, mat=o.active_material_index)
@op("material.new")
def _f(): bpy.data.materials.new("Material")
@op("object.make_single_user")
def _f(type="SELECTED_OBJECTS", object=False, obdata=False, material=False, animation=False, obdata_animation=False):
    for o in bpy.context.selected_objects:
        if obdata and o.data and o.data.users > 1:
            o.data = o.data.copy()
        if material and o.data:
            for s in o.material_slots:
                if s.material and s.material.users > 1:
                    s.material = s.material.copy()
@op("object.make_links_data")
def _f(type="OBDATA"):
    a = _need()
    for o in bpy.context.selected_objects:
        if o == a:
            continue
        if type == "OBDATA":
            o.data = a.data
        elif type == "MATERIAL":
            o.data._d["materials"] = list(a.data._d["materials"]); o.data._touch()
        elif type == "MODIFIERS":
            o._d["modifiers"] = json.loads(json.dumps(a._d["modifiers"])); o._touch()
@op("object.hide_view_set")
def _f(unselected=False):
    for o in SceneObjects():
        if o.select_get() != unselected:
            o.hide_set(True)
@op("object.hide_view_clear")
def _f(select=True):
    for o in SceneObjects():
        o.hide_set(False)
@op("object.move_to_collection")
def _f(collection_index=0, is_new=False, new_collection_name=""):
    c = bpy.data.collections.new(new_collection_name or "Collection") if is_new else ([Collection(0)] + Collection(0).children_recursive)[collection_index]
    if is_new:
        Collection(0).children.link(c)
    for o in bpy.context.selected_objects:
        o._d["collection"] = c._id; o._touch()
@op("object.voxel_remesh")
def _f(): _meshes("remesh", voxel_size=_need("MESH").data._keep().get("remesh_voxel_size", 0.1))
@op("object.quadriflow_remesh")
def _f(**k): raise RuntimeError("b3D has no quadriflow; use object.voxel_remesh")
@op("object.bake")
def _f(**k): raise RuntimeError("b3D does not bake textures")
@op("collection.create")
def _f(name="Collection"):
    c = bpy.data.collections.new(name)
    for o in bpy.context.selected_objects:
        o._d["collection"] = c._id; o._touch()
    Collection(0).children.link(c)

# transform
def _pivot():
    p = [o.matrix_world.translation for o in bpy.context.selected_objects]
    return sum(p, Vector()) / len(p) if p else Vector()
def _xform(m):
    if S.mode == "EDIT":
        for o in _edited():
            w = o.matrix_world
            _on(o, "transform", m=[q for r in (w.inverted_safe() @ m @ w)._r[:3] for q in r])
    else:
        l = [o for o in bpy.context.selected_objects]
        for o, w in [(o, o.matrix_world) for o in l if o.parent not in l]:
            o.matrix_world = m @ w
def _center(c):
    if c is not None and not (hasattr(c, "__len__") and len(c) == 0):
        return Vector(c)
    if S.mode == "EDIT":
        p = [o.matrix_world @ v.co for o in _edited() for v in o.data.vertices if v.select]
        return sum(p, Vector()) / len(p) if p else Vector()
    return _pivot()
@op("transform.translate")
def _f(value=(0, 0, 0), constraint_axis=(False, False, False), orient_type="GLOBAL"):
    v = Vector(value)
    if S.mode != "EDIT":
        l = bpy.context.selected_objects
        for o in l:
            if o.parent not in l:
                o.location = o.location + ((o.parent.matrix_world @ o.matrix_parent_inverse).to_3x3().inverted_safe() @ v if o.parent else v)
        return
    if orient_type == "NORMAL":
        for o in _edited():
            n = sum((p.normal * p.area for p in o.data.polygons if p.select), Vector()).normalized()
            _on(o, "transform", m=[q for r in Matrix.Translation(n * v.z)._r[:3] for q in r])
        return
    _xform(Matrix.Translation(v))
@op("transform.rotate")
def _f(value=0.0, orient_axis="Z", axis=None, center_override=None, constraint_axis=(False, False, False)):
    a = axis if axis is not None else orient_axis
    c = _center(center_override)
    if S.mode != "EDIT" and center_override is None:
        r = Matrix.Rotation(value, 4, a)
        l = bpy.context.selected_objects
        c = _pivot()
        for o, w in [(o, o.matrix_world) for o in l if o.parent not in l]:
            o.matrix_world = Matrix.Translation(c) @ r @ Matrix.Translation(-c) @ w
        return
    _xform(Matrix.Translation(c) @ Matrix.Rotation(value, 4, a) @ Matrix.Translation(-c))
@op("transform.resize")
def _f(value=(1, 1, 1), constraint_axis=(False, False, False), center_override=None):
    v = [value] * 3 if isinstance(value, (int, float)) else list(value)
    l = bpy.context.selected_objects
    if S.mode != "EDIT" and center_override is None and len(l) == 1:
        l[0].scale = [a * b for a, b in zip(l[0].scale, v)]
        return
    c = _center(center_override)
    _xform(Matrix.Translation(c) @ Matrix.Diagonal((*v, 1)) @ Matrix.Translation(-c))
@op("transform.mirror")
def _f(constraint_axis=(True, False, False), center_override=None):
    c = _center(center_override)
    _xform(Matrix.Translation(c) @ Matrix.Diagonal([-1 if q else 1 for q in constraint_axis] + [1]) @ Matrix.Translation(-c))
@op("transform.shrink_fatten")
def _f(value=0.0, use_even_offset=False): _medit("shrink_fatten", value=value)
@op("transform.edge_crease")
def _f(value=0.0): _medit("edge_crease", value=value)
@op("transform.tosphere")
def _f(value=0.0):
    for o in _edited():
        v = [q for q in o.data.vertices if q.select]
        c = sum((q.co for q in v), Vector()) / max(len(v), 1)
        r = sum((q.co - c).length for q in v) / max(len(v), 1)
        for q in v:
            q.co = q.co.lerp(c + (q.co - c).normalized() * r, value)

# the mesh in edit mode
def _on(o, name, **k): return S.op("mesh_op", data=o.data._id, op=name, mode=S.sel, **k)
def _medit(name, **k):
    l = _edited()
    if not l:
        raise RuntimeError(f"Error: bpy.ops.mesh.{name}: edit mode is needed (bpy.ops.object.mode_set(mode='EDIT'))")
    err = None
    for o in {q._d["data"]: q for q in l}.values():
        try:
            _on(o, name, **k)
            err = err or 0
        except EngineError as e:
            err = e if err is None else err
    if err:
        raise err
def _mop(name, **ren):
    """an operator that has the same name and values in the engine"""
    def f(**k): _medit(name, **{ren.get(a, a): int(b) if isinstance(b, bool) else list(b) if hasattr(b, "__len__") and not isinstance(b, str) else b for a, b in k.items()})
    return f
for _n in ("select_all", "select_linked", "select_more", "select_less", "select_non_manifold", "select_random", "select_face_by_sides", "edge_face_add", "convex_hull", "reveal", "hide", "symmetrize_", "subdivide", "merge", "remove_doubles", "delete", "dissolve_verts", "dissolve_edges", "dissolve_faces", "dissolve_limited", "bridge_edge_loops", "quads_convert_to_tris", "tris_convert_to_quads", "normals_make_consistent", "flip_normals", "duplicate", "split", "vertices_smooth", "spin", "poke", "vert_connect_path", "mark_seam", "mark_sharp", "faces_shade_smooth", "faces_shade_flat", "edge_collapse", "wireframe", "solidify", "bevel", "shrink_fatten"):
    if _n[-1] != "_":
        OPS["mesh." + _n] = _mop(_n)
OPS["mesh.inset"] = _mop("inset", use_individual="use_individual")
OPS["mesh.fill"] = OPS["mesh.fill_grid"] = OPS["mesh.fill_holes"] = lambda **k: _medit("edge_face_add")
OPS["mesh.vert_connect"] = _mop("vert_connect_path")
OPS["mesh.symmetrize"] = lambda direction="NEGATIVE_X", threshold=0.0001: _medit("symmetrize", axis="XYZ".index(direction[-1]), negative=int(direction.startswith("NEGATIVE")))
OPS["mesh.bisect"] = lambda plane_co=(0, 0, 0), plane_no=(0, 0, 1), use_fill=False, clear_inner=False, clear_outer=False, threshold=0.0001, **k: [_on(o, "bisect", co=list(o.matrix_world.inverted_safe() @ Vector(plane_co)), no=list(o.matrix_world.to_3x3().transposed() @ Vector(plane_no)), fill=int(use_fill), clear_inner=int(clear_inner), clear_outer=int(clear_outer), selected=1) for o in _edited()] and {"FINISHED"}
OPS["mesh.faces_select_linked_flat"] = lambda sharpness=0.0174533: _medit("select_coplanar", angle=sharpness)
OPS["mesh.select_similar"] = lambda type="NORMAL", compare="EQUAL", threshold=0.0: _medit("select_similar", angle=max(threshold, 0.02))
OPS["mesh.loop_multi_select"] = lambda ring=False: _medit("select_ring" if ring else "select_loop")
OPS["mesh.unsubdivide"] = lambda iterations=2: _medit("decimate", ratio=0.25)
OPS["mesh.decimate"] = lambda ratio=1.0, **k: _medit("decimate", ratio=ratio)
OPS["mesh.randomize"] = OPS["transform.vertex_random"] = lambda offset=0.0, uniform=0.0, normal=0.0, seed=0: _medit("randomize", value=offset, seed=seed)
@op("mesh.select_mode")
def _f(use_extend=False, use_expand=False, type="VERT", action="ENABLE"): S.sel = ("VERT", "EDGE", "FACE").index(type)
@op("mesh.extrude_region_move", "mesh.extrude_context_move", "mesh.extrude_region")
def _f(MESH_OT_extrude_region=None, TRANSFORM_OT_translate=None, **k):
    t = TRANSFORM_OT_translate or {}
    v = list(t.get("value", (0, 0, 0)))
    if t.get("orient_type") == "NORMAL":
        return _medit("extrude", normal=v[2])
    for o in _edited():
        _on(o, "extrude", value=list(o.matrix_world.to_3x3().inverted_safe() @ Vector(v)))
@op("mesh.extrude_region_shrink_fatten")
def _f(MESH_OT_extrude_region=None, TRANSFORM_OT_shrink_fatten=None): _medit("extrude", shrink=(TRANSFORM_OT_shrink_fatten or {}).get("value", 0.0))
@op("mesh.extrude_faces_move")
def _f(MESH_OT_extrude_faces_indiv=None, TRANSFORM_OT_shrink_fatten=None): _medit("extrude_faces", shrink=(TRANSFORM_OT_shrink_fatten or {}).get("value", 0.0))
@op("mesh.duplicate_move")
def _f(MESH_OT_duplicate=None, TRANSFORM_OT_translate=None):
    _medit("duplicate")
    OPS["transform.translate"](**{a: b for a, b in (TRANSFORM_OT_translate or {}).items() if a in ("value", "orient_type")})
@op("mesh.loopcut_slide", "mesh.loopcut")
def _f(MESH_OT_loopcut=None, TRANSFORM_OT_edge_slide=None, number_cuts=1, edge_index=0):
    a = dict({"number_cuts": number_cuts, "edge_index": edge_index}, **(MESH_OT_loopcut or {}))
    _medit("loopcut", edge=a["edge_index"], cuts=a["number_cuts"], slide=(TRANSFORM_OT_edge_slide or {}).get("value", 0.0), smoothness=a.get("smoothness", 0))
@op("mesh.separate")
def _f(type="SELECTED"): S.op("separate", id=_need("MESH")._id, type=type)
@op("mesh.uv_texture_add")
def _f(): _need("MESH").data.uv_layers.new()
@op("mesh.customdata_custom_splitnormals_clear", "mesh.set_normals_from_faces", "mesh.average_normals")
def _f(**k): pass
@op("uv.smart_project")
def _f(angle_limit=1.15192, island_margin=0.0, area_weight=0.0, correct_aspect=True, scale_to_bounds=False, **k): _uv("uv_smart_project", angle=angle_limit if angle_limit < 3.2 else math.radians(angle_limit), margin=max(island_margin, 0.001))
@op("uv.unwrap")
def _f(method="ANGLE_BASED", margin=0.001, **k): _uv("uv_unwrap", margin=max(margin, 0.001))
@op("uv.lightmap_pack")
def _f(**k): _uv("uv_smart_project", angle=0.1, margin=0.01)
OPS["uv.pack_islands"] = lambda margin=0.001, **k: _uv("uv_pack", margin=margin)
OPS["uv.cube_project"] = lambda cube_size=1.0, **k: _uv("uv_cube", size=cube_size)
OPS["uv.cylinder_project"] = lambda **k: _uv("uv_cylinder")
OPS["uv.sphere_project"] = lambda **k: _uv("uv_sphere")
OPS["uv.reset"] = lambda: _uv("uv_reset")
OPS["uv.select_all"] = OPS["uv.average_islands_scale"] = lambda **k: None
def _uv(name, **k):
    if S.mode == "EDIT":
        _medit(name, selected=1, **k)
    else:
        S.op(name, **k)
@op("curve.select_all", "font.select_all")
def _f(action="TOGGLE"): pass
@op("curve.cyclic_toggle")
def _f(direction="CYCLIC_U"):
    for s in _need("CURVE").data.splines:
        s.use_cyclic_u = not s.use_cyclic_u
@op("curve.spline_type_set")
def _f(type="POLY", use_handles=False):
    for s in _need("CURVE").data.splines:
        s.type = type
@op("curve.handle_type_set")
def _f(type="AUTOMATIC"):
    t = {"AUTOMATIC": "AUTO", "FREE_ALIGN": "FREE"}.get(type, type)
    for s in _need("CURVE").data.splines:
        for p in s.bezier_points:
            p.handle_left_type = p.handle_right_type = t

# pictures, files, the rest
def _frame_name(path, f):
    path = bpy.path.abspath(path or os.path.join(tempfile.gettempdir(), "render"))
    b, e = os.path.splitext(path)
    if e.lower() not in (".png", ".jpg", ".jpeg"):
        b, e = path, ".jpg" if ImageSettings().file_format == "JPEG" else ".png"
    m = re.search(r"#+", os.path.basename(b))
    if m:
        d, n = os.path.split(b)
        return os.path.join(d, re.sub(r"#+", lambda q: f"{f:0{len(q[0])}d}", n)) + e
    return f"{b}{f:04d}{e}"
def _still(path):
    b, e = os.path.splitext(path)
    return path if e.lower() in (".png", ".jpg", ".jpeg") else path + (".jpg" if ImageSettings().file_format == "JPEG" else ".png")
@op("render.render")
def _f(animation=False, write_still=False, use_viewport=False, layer="", scene="", frame_start=0, frame_end=0):
    s = Scene()
    if s.camera is None:
        raise RuntimeError("Error: Cannot render, no camera")
    k, lim = {}, s.cycles.time_limit
    if lim:
        k["seconds"] = lim
    if animation:
        was = s.frame_current
        for f in range(frame_start or s.frame_start, (frame_end or s.frame_end) + 1, max(1, s.frame_step)):
            s.frame_set(f)
            p = _frame_name(s.render.filepath, f)
            os.makedirs(os.path.dirname(p) or ".", exist_ok=True)
            S.op("render", path=p, **k)
        s.frame_set(was)
        return
    r = S.op("render", **k)
    RenderResult.last = (r["width"], r["height"], base64.b64decode(r["px8"]))
    if write_still:
        if not s.render.filepath:
            raise RuntimeError("Error: scene.render.filepath is empty")
        p = _still(bpy.path.abspath(s.render.filepath))
        os.makedirs(os.path.dirname(p) or ".", exist_ok=True)
        if p.lower().endswith(".png"):
            RenderResult()._write(p)
        else:
            S.op("render", path=p, **k)
@op("render.opengl")
def _f(animation=False, write_still=False, view_context=True, sequencer=False, render_keyed_only=False):
    s = Scene()
    st = {"RENDERED": "MATERIAL", "WIREFRAME": "WIREFRAME"}.get(Shading().type, Shading().type)
    def one(path=None):
        k = {"path": path} if path else {}
        if view_context and _view().get("eye"):
            v = _view()
            k.update(eye=v["eye"], half=v["half"], ortho=v["ortho"])
        return S.op("render", style=st, samples=4, **k)
    if animation:
        was = s.frame_current
        for f in range(s.frame_start, s.frame_end + 1, max(1, s.frame_step)):
            s.frame_set(f)
            p = _frame_name(s.render.filepath, f)
            os.makedirs(os.path.dirname(p) or ".", exist_ok=True)
            one(p)
        s.frame_set(was)
        return
    r = one()
    RenderResult.last = (r["width"], r["height"], base64.b64decode(r["px8"]))
    if write_still:
        RenderResult()._write(_still(bpy.path.abspath(s.render.filepath)))
@op("wm.save_as_mainfile", "wm.save_mainfile")
def _f(filepath="", copy=False, compress=False, **k):
    p = bpy.path.abspath(filepath) if filepath else S.raw["filepath"]
    if not p:
        raise RuntimeError("Error: Unable to save an unsaved file with an empty or unset \"filepath\" property")
    if p.lower().endswith(".blend"):
        p = p[:-6] + ".b3d"
        note(f"b3D keeps its scenes in .b3d files: saved as {p}. bpy.ops.wm.b3d_export(filepath=\"x.blend\") writes the meshes for Blender")
    os.makedirs(os.path.dirname(os.path.abspath(p)), exist_ok=True)
    S.op("save", path=p)
@op("wm.open_mainfile")
def _f(filepath="", **k):
    S.op("open", path=bpy.path.abspath(filepath))
@op("wm.read_homefile", "wm.read_factory_settings")
def _f(use_empty=False, **k): S.mode = "OBJECT"; S.local.clear(); S.mesh.clear(); S.op("new", empty=int(use_empty))
@op("wm.append", "wm.link")
def _f(**k): raise RuntimeError("Error: b3D reads whole files only: bpy.ops.wm.b3d_import(filepath='x.blend')")
@op("wm.redraw_timer", "wm.save_userpref", "ed.undo_push", "outliner.item_activate", "screen.animation_cancel", "screen.screen_full_area", "view3d.localview", "wm.console_toggle", "preferences.addon_enable", "ptcache.bake_all", "object.select_linked", "sculpt.sculptmode_toggle")
def _f(**k): pass
@op("ed.undo", "ed.redo")
def _f(): raise RuntimeError("Error: undo is a matter of the window; a script is one step there")
@op("outliner.orphans_purge")
def _f(**k): bpy.data.orphans_purge()
@op("screen.frame_jump")
def _f(end=False): s = Scene(); s.frame_set(s.frame_end if end else s.frame_start)
@op("screen.frame_offset")
def _f(delta=0): Scene().frame_set(_frame() + delta)
@op("screen.animation_play")
def _f(**k): link.call("ui", {"play": 1})
@op("anim.keyframe_insert", "anim.keyframe_insert_menu", "anim.keyframe_insert_by_name")
def _f(type="LocRotScale", **k):
    for o in bpy.context.selected_objects:
        for a, p in (("Loc", "location"), ("Rot", "rotation_quaternion" if o.rotation_mode == "QUATERNION" else "rotation_euler"), ("Scal", "scale")):
            if a in type or type == "Available":
                o.keyframe_insert(p)
@op("anim.keyframe_clear_v3d")
def _f(**k):
    for o in bpy.context.selected_objects:
        o.animation_data_clear()
@op("view3d.camera_to_view")
def _f():
    c = Scene().camera
    if not c:
        OPS["object.camera_add"]()
        c = Scene().camera
    c.matrix_world = Region3D()._m()
@op("view3d.view_selected", "view3d.view_all")
def _f(**k): S.flush(); link.call("ui", {"frame": 1})
OPS["view3d.view_all"] = lambda **k: (S.flush(), link.call("ui", {"frame": 2}))[0]
@op("view3d.view_axis")
def _f(type="FRONT", align_active=False, relative=False): link.call("ui", {"axis": type})
@op("view3d.view_camera")
def _f(): link.call("ui", {"persp": "CAMERA"})
@op("view3d.view_persportho")
def _f(): link.call("ui", {"persp": "TOGGLE"})
@op("view3d.camera_to_view_selected")
def _f():
    c = _cam = Scene().camera
    p = [o.matrix_world @ Vector(q) for o in bpy.context.selected_objects for q in o.bound_box]
    if not c or not p:
        raise RuntimeError("Error: a camera and selected objects are needed")
    m = c.matrix_world
    mid = sum(p, Vector()) / len(p)
    f = c.data.view_frame(Scene())
    i = m.to_3x3().transposed()
    d = max(max(abs((i @ (q - mid)).x) / abs(f[0].x), abs((i @ (q - mid)).y) / abs(f[0].y)) + (i @ (q - mid)).z for q in p)
    m.translation = mid + m.to_3x3() @ Vector((0, 0, d * 1.03))
    c.matrix_world = m
@op("view3d.snap_cursor_to_center")
def _f(): Cursor().location = (0, 0, 0)
@op("view3d.snap_cursor_to_selected")
def _f(): Cursor().location = _center(None)
@op("view3d.snap_selected_to_cursor")
def _f(use_offset=False):
    for o in bpy.context.selected_objects:
        o.location = Cursor().location
@op("image.open")
def _f(filepath="", **k): bpy.data.images.load(filepath)
@op("image.save_as")
def _f(filepath="", **k): RenderResult()._write(filepath)
@op("import_scene.vrm")
def _f(filepath="", pose="stand", face=None, height=0.0, light=0.7, outline=True, sway=True, wind=2.0, **k):
    """of b3D: pose = t a stand wave chest sit, or {"base": "stand", "head": (x, y, z), "leftFingers": ...} in degrees about her left, up and the front;
    face = "happy" or {"happy": 0.6, "blink": 1, "Fcl_MTH_A": 0.3}; height in metres; light = how much shines by itself, as in a drawing;
    sway: hair and clothes that hang from the spring bones of the file get a CLOTH modifier, wind (m/s) moves them a little"""
    p = bpy.path.abspath(filepath)
    if not os.path.isfile(p):
        raise RuntimeError(f"Error: Cannot read '{p}'")
    if isinstance(pose, dict):
        pose = {a: b if isinstance(b, str) else [float(x) for x in b] for a, b in pose.items()}
    S.op("import", path=p, pose=pose, height=float(height), light=float(light), outline=int(bool(outline)), sway=int(bool(sway)), wind=float(wind), **({"face": face} if face else {}))
def _imp(filepath="", files=None, directory="", **k):
    l = [os.path.join(directory, f["name"] if isinstance(f, dict) else f.name) for f in files] if files else [filepath]
    for p in l:
        p = bpy.path.abspath(p)
        if not os.path.isfile(p):
            raise RuntimeError(f"Error: Cannot read '{p}'")
        S.op("import", path=p)
        z = k.get("global_scale", 1.0) or 1.0
        if z != 1.0:
            for o in bpy.context.selected_objects:
                o.scale = o.scale * z
def _exp(filepath="", use_selection=False, export_selected_objects=False, selected_only=False, export_format="", **k):
    p = bpy.path.abspath(filepath)
    if export_format and not p.lower().endswith((".glb", ".gltf")):
        p += ".glb" if export_format == "GLB" else ".gltf"
    if export_format == "GLB" and p.lower().endswith(".gltf"):
        p = p[:-5] + ".glb"
    elif export_format in ("GLTF_SEPARATE", "GLTF_EMBEDDED") and p.lower().endswith(".glb"):
        p = p[:-4] + ".gltf"
    os.makedirs(os.path.dirname(os.path.abspath(p)), exist_ok=True)
    S.op("export", path=p, selected=int(bool(use_selection or export_selected_objects or selected_only)))
for _n in ("import_scene.gltf", "wm.obj_import", "import_scene.obj", "wm.stl_import", "import_mesh.stl", "wm.ply_import", "import_mesh.ply", "import_scene.fbx", "wm.fbx_import", "wm.collada_import", "import_mesh.threemf", "import_scene.max3ds", "wm.b3d_import"):
    OPS[_n] = _imp
def _ext(e):
    def f(filepath="", **k):
        return _exp(filepath if filepath.lower().endswith(e) or (e == ".glb" and filepath.lower().endswith(".gltf")) else filepath + e, **k)
    return f
for _n, _e in (("export_scene.gltf", ".glb"), ("wm.obj_export", ".obj"), ("export_scene.obj", ".obj"), ("wm.stl_export", ".stl"), ("export_mesh.stl", ".stl"), ("wm.ply_export", ".ply"), ("export_mesh.ply", ".ply"), ("export_scene.fbx", ".fbx"), ("wm.collada_export", ".dae"), ("export_mesh.threemf", ".3mf")):
    OPS[_n] = _ext(_e)
OPS["wm.b3d_export"] = _exp                                  # the end of the name says which format
@op("wm.alembic_import", "wm.alembic_export", "wm.usd_import", "wm.usd_export")
def _f(**k): raise RuntimeError("Error: b3D reads .blend, glTF, FBX, OBJ, STL, PLY, 3MF, COLLADA, 3DS, OFF, STEP, BRep, FCStd and bCad files, and writes .blend, glTF, FBX, OBJ, STL, PLY, 3MF, COLLADA and OFF")
@op("rigidbody.object_add", "rigidbody.world_add", "object.particle_system_add", "object.effector_add", "object.quick_smoke", "object.quick_fur", "fluid.bake_all", "nla.bake", "object.gpencil_add", "object.metaball_add", "object.volume_add", "object.speaker_add", "object.lightprobe_add")
def _f(**k): raise RuntimeError("Error: b3D has no simulation, particles, grease pencil, metaballs or volumes")

# ── bmesh ─────────────────────────────────────────────────────────────
class BElem:
    def __init__(self): self.index, self.select, self.hide, self.tag, self.is_valid, self._lay = -1, False, False, False, True, {}
    def select_set(self, x):
        self.select = x
        for v in getattr(self, "verts", ()):
            v.select = x
    def hide_set(self, x): self.hide = x
    def __getitem__(self, l): return self._lay.get(l.key, l.new())if not hasattr(l, "get") else l.get(self)
    def __setitem__(self, l, x): self._lay[l.key] = x if not hasattr(l, "put") else l.put(self, x)
    def copy_from(self, o): self.select, self._lay = o.select, dict(o._lay)
    def __lt__(self, o): return self.index < o.index
class BMVert(BElem):
    def __init__(self, co):
        BElem.__init__(self)
        self._co = Vector(co)
        self.link_edges, self.link_faces = [], []
    co = property(lambda s: s._co, lambda s, v: setattr(s, "_co", Vector(v)))
    link_loops = property(lambda s: [l for f in s.link_faces for l in f.loops if l.vert is s])
    @property
    def normal(self): return sum((Vector(_newell([v.co for v in f.verts])) for f in self.link_faces), Vector()).normalized()
    is_manifold = property(lambda s: all(e.is_manifold for e in s.link_edges) and bool(s.link_edges))
    is_boundary = property(lambda s: any(e.is_boundary for e in s.link_edges))
    is_wire = property(lambda s: not s.link_faces)
    def normal_update(self): pass
    def calc_shell_factor(self): return 1.0
    def calc_edge_angle(self, fallback=None): return (self.link_edges[0].other_vert(self).co - self.co).angle(self.co - self.link_edges[1].other_vert(self).co) if len(self.link_edges) == 2 else fallback
class BMEdge(BElem):
    def __init__(self, a, b):
        BElem.__init__(self)
        self.verts, self.link_faces, self.smooth, self.seam, self.crease = (a, b), [], True, False, 0.0
        a.link_edges.append(self), b.link_edges.append(self)
    is_manifold = property(lambda s: len(s.link_faces) == 2)
    is_boundary = property(lambda s: len(s.link_faces) == 1)
    is_wire = property(lambda s: not s.link_faces)
    is_contiguous = is_manifold
    link_loops = property(lambda s: [l for f in s.link_faces for l in f.loops if l.edge is s])
    def other_vert(self, v): return self.verts[1] if v is self.verts[0] else self.verts[0] if v is self.verts[1] else None
    def calc_length(self): return (self.verts[0].co - self.verts[1].co).length
    def calc_face_angle(self, fallback=None):
        if len(self.link_faces) != 2:
            if fallback is None:
                raise ValueError("BMEdge.calc_face_angle(): edge doesn't use 2 faces")
            return fallback
        return self.link_faces[0].normal.angle(self.link_faces[1].normal, 0.0)
    def calc_face_angle_signed(self, fallback=None):
        a = self.calc_face_angle(fallback)
        f, g = self.link_faces[:2] if len(self.link_faces) == 2 else (None, None)
        return a if not f or (g.calc_center_median() - f.calc_center_median()).dot(f.normal) <= 0 else -a
    is_convex = property(lambda s: s.calc_face_angle_signed(0) >= 0)
class BMLoop(BElem):
    def __init__(self, f, v, e): BElem.__init__(self); self.face, self.vert, self.edge = f, v, e
    link_loop_next = property(lambda s: s.face.loops[(s.face.loops.index(s) + 1) % len(s.face.loops)])
    link_loop_prev = property(lambda s: s.face.loops[s.face.loops.index(s) - 1])
    link_loops = property(lambda s: [l for l in s.edge.link_loops if l is not s])
    link_loop_radial_next = property(lambda s: (s.link_loops or [s])[0])
    def calc_angle(self): return (self.link_loop_next.vert.co - self.vert.co).angle(self.link_loop_prev.vert.co - self.vert.co, 0.0)
    def calc_normal(self): return self.face.normal
class BMFace(BElem):
    def __init__(self, bm, verts):
        BElem.__init__(self)
        self.verts, self.material_index, self.smooth = list(verts), 0, False
        self.edges = [bm._edge(a, b) for a, b in zip(self.verts, self.verts[1:] + self.verts[:1])]
        self.loops = [BMLoop(self, v, e) for v, e in zip(self.verts, self.edges)]
        for q in self.verts + self.edges:
            q.link_faces.append(self)
    normal = property(lambda s: Vector(_newell([v.co for v in s.verts])).normalized())
    def calc_area(self): return Vector(_newell([v.co for v in self.verts])).length / 2
    def calc_center_median(self): return sum((v.co for v in self.verts), Vector()) / len(self.verts)
    calc_center_bounds = calc_center_median_weighted = calc_center_median
    def calc_perimeter(self): return sum(e.calc_length() for e in self.edges)
    def calc_tangent_edge(self): return (self.verts[1].co - self.verts[0].co).normalized()
    def normal_update(self): pass
    def normal_flip(self):
        self.verts.reverse()
        self.loops.reverse()
        self.edges = self.edges[:-1][::-1] + self.edges[-1:]
        for l, e in zip(self.loops, self.edges):
            l.edge = e
class BSeq:
    def __init__(self, bm, kind): self.bm, self.k, self.l, self.layers = bm, kind, [], BLayers(kind)
    def __len__(self): return len(self.l)
    def __iter__(self): return iter(list(self.l))
    def __contains__(self, q): return q in self.l
    def __getitem__(self, i): return self.l[i]
    def index_update(self):
        for i, q in enumerate(self.l):
            q.index = i
    def ensure_lookup_table(self): self.index_update()
    def sort(self, key=None, reverse=False): self.l.sort(key=key, reverse=reverse); self.index_update()
    def new(self, a=None, example=None):
        if self.k == "v":
            q = BMVert(a if a is not None else (0, 0, 0))
        elif self.k == "e":
            if self.get(a):
                raise ValueError("edges.new(): this edge exists")
            return self.bm._edge(*a)
        else:
            a = list(a)
            if len(a) < 3:
                raise ValueError("faces.new((...)): sequence too small")
            if len(set(a)) != len(a):
                raise ValueError("faces.new(...): found the same (BMVert) used multiple times")
            if self.get(a):
                raise ValueError("faces.new(verts): face already exists")
            q = BMFace(self.bm, a)
            if example:
                q.material_index, q.smooth = example.material_index, example.smooth
        q.index = len(self.l)
        self.l.append(q)
        return q
    def get(self, a, d=None):
        a = list(a)
        s = set(a)
        return next((q for q in (a[0].link_edges if self.k == "e" else a[0].link_faces) if set(q.verts) == s), d)
    def remove(self, q):
        if self.k == "v":
            for e in list(q.link_edges):
                self.bm.edges.remove(e)
        elif self.k == "e":
            for f in list(q.link_faces):
                self.bm.faces.remove(f)
            for v in q.verts:
                v.link_edges.remove(q)
        else:
            for w in q.verts + q.edges:
                w.link_faces.remove(q)
        q.is_valid = False
        if not getattr(self.bm, "_late", False):             # delete() takes them all out at once
            self.l.remove(q)
    active = None
class BLayers:
    def __init__(self, kind): self.kind, self.made = kind, {}
    def __getattr__(self, n):
        if n[:2] == "__":
            raise AttributeError(n)
        me = self
        class L:
            def verify(s): return s.new() if n not in me.made else me.made[n]
            def new(s, name=None):
                me.made[n] = types.SimpleNamespace(key=n, name=name or n, new={"uv": lambda: BUV()}.get(n, lambda: Vector((1, 1, 1, 1)) if "color" in n else 0.0))
                return me.made[n]
            active = property(lambda s: me.made.get(n))
            def get(s, name, d=None): return me.made.get(n, d)
            def keys(s): return [n] if n in me.made else []
            def __len__(s): return n in me.made
            def __getitem__(s, i): return me.made[n]
            def remove(s, l): me.made.pop(n, None)
        return L()
class BUV:
    def __init__(self, uv=(0, 0)): self._uv, self.select = Vector(uv), False
    uv = property(lambda s: s._uv, lambda s, v: setattr(s, "_uv", Vector(v)))
class BMesh:
    is_valid, is_wrapped = True, False
    def __init__(self): self.clear()
    def clear(self):
        self.verts, self.edges, self.faces, self.loops = BSeq(self, "v"), BSeq(self, "e"), BSeq(self, "f"), BSeq(self, "l")
        self.select_history, self.select_mode = [], {"VERT"}
    def free(self): self.is_valid = False
    def _edge(self, a, b):
        for e in a.link_edges:
            if b in e.verts:
                return e
        e = BMEdge(a, b)
        e.index = len(self.edges.l)
        self.edges.l.append(e)
        return e
    def copy(self): b = BMesh(); b._load(self._geo()); return b
    def _load(self, g, keep=False):
        """from arrays; with keep, what is at the same place stays the same object"""
        ov = {}
        of = {}
        if keep:
            for v in self.verts:
                ov.setdefault(tuple(v.co._v), v)
            for f in self.faces:
                of[frozenset(tuple(v.co._v) for v in f.verts)] = f
        lay = [q.layers for q in (self.verts, self.edges, self.faces, self.loops)]
        self.clear()
        for q, l in zip((self.verts, self.edges, self.faces, self.loops), lay):
            q.layers = l
        used = set()
        for i in range(g.nv):
            v = ov.get(tuple(g.pt(i)))
            if v is None or id(v) in used:
                v = BMVert(g.pt(i))
            else:
                v.link_edges, v.link_faces = [], []
            used.add(id(v))
            v.index, v.select, v.hide, v.is_valid = i, bool(g.vf[i] & 1), bool(g.vf[i] & 4), True
            self.verts.l.append(v)
        if g.uv is not None:
            self.loops.layers.uv.verify()
        if g.col is not None:
            self.loops.layers.color.verify()
        for i in range(g.nf):
            vs = [self.verts.l[k] for k in g.face(i)]
            f = of.pop(frozenset(tuple(v.co._v) for v in vs), None)
            n = BMFace(self, vs)
            if f is not None:
                f.verts, f.edges, f.loops, f.is_valid = n.verts, n.edges, n.loops, True
                for q in n.verts + n.edges:
                    q.link_faces[q.link_faces.index(n)] = f
                for l in f.loops:
                    l.face = f
                n = f
            n.index, n.select, n.smooth, n.material_index, n.hide = i, bool(g.ff[i] & 1), bool(g.ff[i] & 2), g.fm[i], bool(g.ff[i] & 4)
            for k, l in enumerate(n.loops, g.fo[i]):
                l.index = k
                if g.uv is not None:
                    l._lay["uv"] = BUV(g.uv[k * 2:k * 2 + 2])
                if g.col is not None:
                    l._lay["color"] = Vector(g.col[k * 4:k * 4 + 4])
            self.faces.l.append(n)
        for i in range(g.ne):
            e = self._edge(self.verts.l[g.e[i * 2]], self.verts.l[g.e[i * 2 + 1]])
            e.select, e.smooth, e.seam, e.crease = bool(g.ef[i] & 1), not g.ef[i] & 2, bool(g.ef[i] & 8), g.ec[i]
        self.edges.index_update()
    def _geo(self):
        g = Geo()
        for i, v in enumerate(self.verts.l):
            v.index = i
            g.add_vert(v.co._v, int(v.select) | 4 * v.hide)
        ll = self.loops.layers.made
        uv, col = "uv" in ll, "color" in ll or "float_color" in ll
        for f in self.faces.l:
            g.add_face([v.index for v in f.verts], f.material_index, int(f.select) | 2 * bool(f.smooth) | 4 * f.hide)
        if uv:
            g.uv = array.array("d", [x for f in self.faces.l for l in f.loops for x in (l._lay["uv"].uv if "uv" in l._lay else (0, 0))])
        if col:
            g.col = array.array("f", [x for f in self.faces.l for l in f.loops for x in ([*(l._lay.get("color") or l._lay.get("float_color") or (1, 1, 1, 1)), 1.0][:4])])
        for e in self.edges.l:
            g.e.extend((e.verts[0].index, e.verts[1].index))
            g.ef.append(int(e.select) | 2 * (not e.smooth) | 8 * e.seam)
            g.ec.append(e.crease)
        g.link()
        return g
    def from_mesh(self, me, face_normals=True, vertex_normals=True, use_shape_key=False, shape_key_index=0): self._load(me._g)
    def from_object(self, o, depsgraph, cage=False, face_normals=True, vertex_normals=True): self._load(o.evaluated_get(depsgraph).to_mesh()._g)
    def to_mesh(self, me): me._g.set(self._geo()); me._chg()
    def normal_update(self): pass
    def transform(self, m, filter=None):
        for v in self.verts:
            v.co = m @ v.co
    def select_flush(self, x):
        for q in self.edges.l + self.faces.l:
            q.select = all(v.select for v in q.verts)
    def select_flush_mode(self): self.select_flush(True)
    def calc_volume(self, signed=False):
        v = sum(f.verts[0].co.dot(f.verts[i].co.cross(f.verts[i + 1].co)) for f in self.faces for i in range(1, len(f.verts) - 1)) / 6
        return v if signed else abs(v)
    def calc_loop_triangles(self): return [(f.loops[0], f.loops[i], f.loops[i + 1]) for f in self.faces for i in range(1, len(f.loops) - 1)]
    # steps that the engine does
    def _run(self, name, sel=None, **k):
        if sel is not None:
            for q in self.verts.l + self.edges.l + self.faces.l:
                q.select = False
            for q in sel:
                q.select = True
                for v in getattr(q, "verts", ()):
                    v.select = True
            for e in self.edges.l:
                e.select = e.select or any(f.select for f in e.link_faces)
        g = Geo(link.call("mesh_run", {"mesh": self._geo().dump(), "steps": [dict(k, op=name)]}))
        old = {id(q) for q in self.verts.l + self.faces.l}
        self._load(g, True)
        self._new = [q for q in self.verts.l + self.edges.l + self.faces.l if id(q) not in old]
        return self
    def _sel(self): return [q for q in self.verts.l + self.edges.l + self.faces.l if q.select]
def _bv(l): return [q for q in l if isinstance(q, BMVert)]
def _all_v(l):
    s = {}
    for q in l:
        for v in ([q] if isinstance(q, BMVert) else q.verts):
            s[id(v)] = v
    return list(s.values())
class BOps:
    def __getattr__(self, n): raise AttributeError(f'bmesh.ops: operator "{n}" doesn\'t exist in b3D; available: {", ".join(q for q in dir(BOps) if q[0] != "_")}')
    def __dir__(self): return [q for q in dir(BOps) if q[0] != "_"]
    # shapes
    def _prim(self, bm, matrix=None, calc_uvs=False, **k):
        g = Geo(link.call("mesh_run", {"prim": k}))
        m = matrix or Matrix()
        v = [bm.verts.new((m.to_4x4() @ Vector(g.pt(i)))) for i in range(g.nv)]
        for f in range(g.nf):
            q = bm.faces.new([v[i] for i in g.face(f)])
        for i in range(g.ne):
            bm._edge(v[g.e[i * 2]], v[g.e[i * 2 + 1]])
        return {"verts": v}
    def create_cube(self, bm, size=1.0, matrix=None, calc_uvs=False): return self._prim(bm, matrix, type="cube", size=size)
    def create_grid(self, bm, x_segments=1, y_segments=1, size=1.0, matrix=None, calc_uvs=False): return self._prim(bm, matrix, type="grid", x_subdivisions=max(x_segments, 1), y_subdivisions=max(y_segments, 1), size=size * 2)
    def create_uvsphere(self, bm, u_segments=32, v_segments=16, radius=1.0, matrix=None, calc_uvs=False, **k): return self._prim(bm, matrix, type="uv_sphere", segments=u_segments, ring_count=v_segments, radius=radius)
    def create_icosphere(self, bm, subdivisions=1, radius=1.0, matrix=None, calc_uvs=False, **k): return self._prim(bm, matrix, type="ico_sphere", subdivisions=subdivisions, radius=radius)
    def create_monkey(self, bm, matrix=None, calc_uvs=False): return self._prim(bm, matrix, type="monkey")
    def create_cone(self, bm, cap_ends=False, cap_tris=False, segments=32, radius1=1.0, radius2=0.0, depth=2.0, matrix=None, calc_uvs=False, **k): return self._prim(bm, matrix, type="cone", vertices=segments, radius1=radius1, radius2=radius2, depth=depth, end_fill_type="NGON" if cap_ends else "NOTHING")
    def create_circle(self, bm, cap_ends=False, cap_tris=False, segments=32, radius=1.0, matrix=None, calc_uvs=False, **k): return self._prim(bm, matrix, type="circle", vertices=segments, radius=radius, fill_type="NGON" if cap_ends else "NOTHING")
    def create_vert(self, bm, co=(0, 0, 0)): return {"vert": [bm.verts.new(co)]}
    # moving
    def translate(self, bm, vec=(0, 0, 0), space=None, verts=(), use_shapekey=False):
        for v in verts:
            v.co = v.co + Vector(vec)
    def transform(self, bm, matrix=None, space=None, verts=(), use_shapekey=False):
        for v in verts:
            v.co = matrix.to_4x4() @ v.co
    def rotate(self, bm, cent=(0, 0, 0), matrix=None, verts=(), space=None, use_shapekey=False):
        c = Vector(cent)
        for v in verts:
            v.co = c + _as_mat(matrix) @ (v.co - c)
    def scale(self, bm, vec=(1, 1, 1), space=None, verts=(), use_shapekey=False):
        for v in verts:
            v.co = [a * b for a, b in zip(v.co, vec)] if space is None else space.inverted() @ Vector([a * b for a, b in zip(space @ v.co, vec)])
    def smooth_vert(self, bm, verts=(), factor=0.5, use_axis_x=True, use_axis_y=True, use_axis_z=True, **k):
        n = [(v, v.co.lerp(sum((e.other_vert(v).co for e in v.link_edges), Vector()) / len(v.link_edges), factor)) for v in verts if v.link_edges]
        for v, p in n:
            v.co = p
    def smooth_laplacian_vert(self, bm, verts=(), lambda_factor=0.5, **k): self.smooth_vert(bm, verts, min(lambda_factor, 1.0))
    # making and taking away
    def extrude_face_region(self, bm, geom=(), edges_exclude=(), use_keep_orig=False, use_normal_flip=False, use_normal_from_adjacent=False, use_dissolve_ortho_edges=False, use_select_history=False):
        faces = [q for q in geom if isinstance(q, BMFace)]
        fs = {id(f) for f in faces}
        lone = [e for e in geom if isinstance(e, BMEdge) and not any(id(f) in fs for f in e.link_faces)]
        nv = {}
        dup = lambda v: nv.setdefault(id(v), None) or nv.__setitem__(id(v), bm.verts.new(v.co)) or nv[id(v)]
        out, rim = [], []
        for f in faces:
            for e, a, b in zip(f.edges, f.verts, f.verts[1:] + f.verts[:1]):
                if sum(id(g) in fs for g in e.link_faces) == 1:
                    rim.append((a, b, f))
        inner = [v for v in _all_v(faces) if not use_keep_orig and all(id(g) in fs for g in v.link_faces) and not any(v in q[:2] for q in rim)]
        top = []
        for f in faces:
            n = bm.faces.new([dup(v) for v in f.verts], f)
            for a, b in zip(n.loops, f.loops):
                a._lay = dict(b._lay)
            top.append(n)
        for e in lone:
            a, b = e.verts
            top.append(bm.faces.new([a, b, dup(b), dup(a)]))
        for a, b, f in rim:
            bm.faces.new([a, b, dup(b), dup(a)], f)
        sheet = all(len(e.link_faces) - 1 <= 1 for e in {id(e): e for a, b, f in rim for e in f.edges}.values()) and all(sum(id(g) not in fs for g in e.link_faces) == 1 for a, b, f in rim for e in [bm._edge(a, b)])
        if not use_keep_orig:
            for f in faces:
                if sheet:
                    f.normal_flip()
                else:
                    bm.faces.remove(f)
            if not sheet:
                for v in inner:
                    if not v.link_faces:
                        bm.verts.remove(v)
                for e in [e for e in bm.edges if e.is_wire and id(e) not in {id(q) for q in lone} and all(v in inner for v in e.verts)]:
                    bm.edges.remove(e)
        vs = [v for v in nv.values() if v]
        es = {id(e): e for v in vs for e in v.link_edges if all(id(w) in {id(q) for q in vs} for w in e.verts)}
        return {"geom": vs + list(es.values()) + [f for f in top if f.is_valid and (f in top and len(faces))]}
    def extrude_edge_only(self, bm, edges=(), **k): return self.extrude_face_region(bm, list(edges))
    def extrude_discrete_faces(self, bm, faces=(), **k):
        r = []
        for f in list(faces):
            r += [q for q in self.extrude_face_region(bm, [f])["geom"] if isinstance(q, BMFace)]
        return {"faces": r}
    def extrude_vert_indiv(self, bm, verts=(), **k):
        v = [bm.verts.new(q.co) for q in verts]
        return {"verts": v, "edges": [bm._edge(a, b) for a, b in zip(verts, v)]}
    def delete(self, bm, geom=(), context="VERTS"):
        bm._late = True
        try:
            self._delete(bm, geom, context)
        finally:
            bm._late = False
            for s in (bm.verts, bm.edges, bm.faces):
                s.l[:] = [q for q in s.l if q.is_valid]
    def _delete(self, bm, geom, context):
        g = [q for q in geom if q.is_valid]
        if context == "VERTS":
            for q in _bv(g):
                bm.verts.remove(q)
        elif context in ("EDGES", "EDGES_FACES"):
            for q in g:
                if isinstance(q, BMEdge) and q.is_valid:
                    bm.edges.remove(q)
            for q in g:
                if isinstance(q, BMFace) and q.is_valid:
                    bm.faces.remove(q)
        else:
            f = [q for q in g if isinstance(q, BMFace)]
            e, v = [x for q in f for x in q.edges], _all_v(f)
            for q in f:
                bm.faces.remove(q)
            if context in ("FACES", "FACES_KEEP_BOUNDARY"):
                for q in e:
                    if q.is_valid and not q.link_faces:
                        bm.edges.remove(q)
                for q in v:
                    if q.is_valid and not q.link_edges:
                        bm.verts.remove(q)
    def duplicate(self, bm, geom=(), dest=None, **k):
        d = dest or bm
        m = {id(v): d.verts.new(v.co) for v in _all_v(geom)}
        out = list(m.values())
        for q in geom:
            if isinstance(q, BMFace):
                out.append(d.faces.new([m[id(v)] for v in q.verts], q))
            elif isinstance(q, BMEdge):
                out.append(d._edge(*(m[id(v)] for v in q.verts)))
        return {"geom": out, "geom_orig": list(geom), "vert_map": {}}
    def split(self, bm, geom=(), **k): r = self.duplicate(bm, geom); self.delete(bm, [q for q in geom if isinstance(q, BMFace)], "FACES"); return r
    def mirror(self, bm, geom=(), matrix=None, merge_dist=0.001, axis="X", **k):
        r = self.duplicate(bm, geom)["geom"]
        a = "XYZ".index(axis)
        for v in _bv(r):
            v.co[a] = -v.co[a]
            v.co = v.co
        for f in r:
            if isinstance(f, BMFace):
                f.normal_flip()
        self.remove_doubles(bm, bm.verts.l[:], merge_dist)
        return {"geom": [q for q in r if q.is_valid]}
    def remove_doubles(self, bm, verts=(), dist=0.0001):
        bm._run("remove_doubles", list(verts), threshold=dist)
    def pointmerge(self, bm, verts=(), merge_co=(0, 0, 0)): bm._run("merge", list(verts), type="CURSOR", co=list(merge_co))
    def recalc_face_normals(self, bm, faces=()): bm._run("normals_make_consistent", list(faces))
    def reverse_faces(self, bm, faces=(), flip_multires=False):
        for f in faces:
            f.normal_flip()
    def triangulate(self, bm, faces=(), quad_method="BEAUTY", ngon_method="BEAUTY"): bm._run("quads_convert_to_tris", list(faces)); return {"faces": [f for f in bm.faces if f.select], "edges": [], "face_map": {}}
    def join_triangles(self, bm, faces=(), angle_face_threshold=0.7, **k): bm._run("tris_convert_to_quads", list(faces), face_threshold=angle_face_threshold); return {"faces": [f for f in bm.faces if f.select]}
    def subdivide_edges(self, bm, edges=(), cuts=1, smooth=0.0, use_grid_fill=True, **k): bm._run("subdivide", list(edges), number_cuts=cuts, smoothness=smooth); return {"geom_inner": bm._new, "geom_split": bm._new, "geom": bm._sel()}
    subdivide_edgering = subdivide_edges
    def bevel(self, bm, geom=(), offset=0.1, offset_type="OFFSET", segments=1, profile=0.5, affect="EDGES", clamp_overlap=False, vertex_only=False, **k):
        g = list(geom)
        bm._run("bevel", _bv(g) if vertex_only or affect == "VERTICES" else [q for q in g if isinstance(q, BMEdge)] or g, offset=offset, segments=segments, profile=profile, affect="VERTICES" if vertex_only else affect, clamp_overlap=int(clamp_overlap))
        n = bm._new
        return {"faces": [q for q in n if isinstance(q, BMFace)], "edges": [q for q in n if isinstance(q, BMEdge)], "verts": _bv(n)}
    def inset_region(self, bm, faces=(), thickness=0.1, depth=0.0, use_even_offset=True, **k): bm._run("inset", list(faces), thickness=thickness, depth=depth); return {"faces": [q for q in bm._new if isinstance(q, BMFace) and not q.select]}
    def inset_individual(self, bm, faces=(), thickness=0.1, depth=0.0, **k): bm._run("inset", list(faces), thickness=thickness, depth=depth, use_individual=1); return {"faces": [q for q in bm._new if isinstance(q, BMFace) and not q.select]}
    def bisect_plane(self, bm, geom=(), dist=0.0001, plane_co=(0, 0, 0), plane_no=(0, 0, 1), use_snap_center=False, clear_outer=False, clear_inner=False):
        bm._run("bisect", list(geom), co=list(plane_co), no=list(plane_no), clear_outer=int(clear_outer), clear_inner=int(clear_inner))
        c, n = Vector(plane_co), Vector(plane_no).normalized()
        on = lambda v: abs((v.co - c).dot(n)) <= max(dist, 1e-6)
        cut = [v for v in bm.verts if on(v)] + [e for e in bm.edges if all(on(v) for v in e.verts)]
        return {"geom_cut": cut, "geom": bm.verts.l + bm.edges.l + bm.faces.l}
    def dissolve_verts(self, bm, verts=(), **k): bm._run("dissolve_verts", list(verts))
    def dissolve_edges(self, bm, edges=(), use_verts=False, **k): bm._run("dissolve_edges", list(edges)); return {"region": []}
    def dissolve_faces(self, bm, faces=(), use_verts=False): bm._run("dissolve_faces", list(faces)); return {"region": [f for f in bm.faces if f.select]}
    def dissolve_limit(self, bm, angle_limit=0.087, use_dissolve_boundaries=False, verts=(), edges=(), delimit=()): bm._run("dissolve_limited", list(verts) + list(edges), angle_limit=angle_limit); return {"region": []}
    def bridge_loops(self, bm, edges=(), **k): bm._run("bridge_edge_loops", list(edges)); return {"faces": [q for q in bm._new if isinstance(q, BMFace)], "edges": []}
    def contextual_create(self, bm, geom=(), mat_nr=0, use_smooth=False): bm._run("edge_face_add", list(geom)); return {"faces": [q for q in bm._new if isinstance(q, BMFace)], "edges": []}
    def holes_fill(self, bm, edges=(), sides=0): return self.contextual_create(bm, [e for e in edges if e.is_boundary])
    edgeloop_fill = edgenet_fill = triangle_fill = grid_fill = lambda s, bm, edges=(), **k: s.contextual_create(bm, edges)
    def convex_hull(self, bm, input=(), use_existing_faces=False): bm._run("convex_hull"); return {"geom": bm.verts.l + bm.edges.l + bm.faces.l, "geom_interior": [], "geom_unused": [], "geom_holes": []}
    def symmetrize(self, bm, input=(), direction="-X", dist=0.0, **k): bm._run("symmetrize", axis="XYZ".index(direction[-1]), negative=int(direction[0] == "-")); return {"geom": bm.verts.l + bm.edges.l + bm.faces.l}
    def spin(self, bm, geom=(), cent=(0, 0, 0), axis=(0, 0, 1), dvec=(0, 0, 0), angle=6.283185, space=None, steps=12, use_merge=False, use_duplicate=False, **k): bm._run("spin", list(geom), center=list(cent), axis=list(axis), angle=angle, steps=steps, dupli=int(use_duplicate)); return {"geom_last": bm._sel()}
    def poke(self, bm, faces=(), offset=0.0, **k): bm._run("poke", list(faces), offset=offset); return {"verts": _bv(bm._new), "faces": [q for q in bm._new if isinstance(q, BMFace)]}
    def solidify(self, bm, geom=(), thickness=0.0): bm._run("solidify", list(geom), thickness=thickness); return {"geom": bm.verts.l + bm.edges.l + bm.faces.l}
    def wireframe(self, bm, faces=(), thickness=0.02, **k): bm._run("wireframe", list(faces), thickness=thickness); return {"faces": bm.faces.l[:]}
    def connect_verts(self, bm, verts=(), **k): bm._run("vert_connect_path", list(verts)); return {"edges": []}
    connect_vert_pair = connect_verts
    def region_extend(self, bm, geom=(), use_contract=False, **k): bm._run("select_less" if use_contract else "select_more", list(geom)); return {"geom": bm._sel()}
    def weld_verts(self, bm, targetmap={}):
        for a, b in targetmap.items():
            a.co = b.co
        self.remove_doubles(bm, list(targetmap) + list(targetmap.values()), 1e-9)
bmesh = types.ModuleType("bmesh")
bmesh.types = types.ModuleType("bmesh.types")
bmesh.types.__dict__.update(BMesh=BMesh, BMVert=BMVert, BMEdge=BMEdge, BMFace=BMFace, BMLoop=BMLoop)
bmesh.ops = BOps()
bmesh.new = lambda use_operators=True: BMesh()
bmesh.from_edit_mesh = lambda me: _edit_bm(me)
bmesh.update_edit_mesh = lambda me, loop_triangles=True, destructive=True: me._keep()["bm"].to_mesh(me) if "bm" in me._keep() else None
def _edit_bm(me):
    b = BMesh()
    b._load(me._g)
    b.is_wrapped = True
    me._keep()["bm"] = b
    return b
def _split_edge(e, v, fac):
    raise RuntimeError("bmesh.utils.edge_split is not supported by b3D; use bmesh.ops.subdivide_edges")
bmesh.utils = types.SimpleNamespace(edge_split=_split_edge, face_flip=lambda f: f.normal_flip())
bmesh.geometry = types.SimpleNamespace()

# ── gpu: only what is needed to take a picture of the view ────────────
class Buffer_:
    def __init__(self, w, h, raw): self.w, self.h, self.raw, self.dimensions = w, h, raw, [h, w, 4]
    def __array__(self, dtype=None, copy=None):
        import numpy as np
        a = np.frombuffer(self.raw, dtype=np.uint8)
        a = a.reshape(self.dimensions) if not isinstance(self.dimensions, int) else a
        return a.astype(dtype) if dtype is not None else a.copy()
    def __len__(self): return len(self.raw)
    def __getitem__(self, i): return self.raw[i]
    def to_list(self): return list(self.raw)
class Offscreen:
    def __init__(self, width, height, format="RGBA8"): self.width, self.height, self.raw = int(width), int(height), None
    def draw_view3d(self, scene, view_layer, view3d, region, view_matrix, projection_matrix, do_color_management=False, draw_background=True):
        e, p = view_matrix.inverted(), projection_matrix
        persp = abs(p[3][3]) < 0.5
        half = [1 / p[0][0], 1 / p[1][1], (p[0][2] if persp else -p[0][3]) / p[0][0], (p[1][2] if persp else -p[1][3]) / p[1][1]]
        sh, ov = view3d.shading.type, view3d.overlay
        st = "SOLID" if sh == "SOLID" else "WIREFRAME" if sh == "WIREFRAME" else "MATERIAL"
        r = S.op("render", width=self.width, height=self.height, style=st, samples=4, eye=[q for row in e._r[:3] for q in row], half=half, ortho=int(not persp), near=1e-3, overlay=2 if ov.show_overlays and ov.show_wireframes else int(bool(ov.show_overlays)))
        b, w = base64.b64decode(r["px8"]), self.width * 4
        self.raw = b"".join(b[y * w:(y + 1) * w] for y in range(self.height - 1, -1, -1))
    @property
    def texture_color(self): return types.SimpleNamespace(read=lambda: Buffer_(self.width, self.height, self.raw or bytes(self.width * self.height * 4)), width=self.width, height=self.height)
    def free(self): self.raw = None
    @contextlib.contextmanager
    def bind(self): yield self
gpu = types.ModuleType("gpu")
gpu.types = types.SimpleNamespace(GPUOffScreen=Offscreen, Buffer=Buffer_)

# ── bpy itself ────────────────────────────────────────────────────────
bpy = types.ModuleType("bpy")
bpy.data, bpy.context, bpy.ops = Data(), Context(), Ops()
class _Handlers:
    def __init__(self):
        for n in ("frame_change_pre", "frame_change_post", "render_pre", "render_post", "render_complete", "render_cancel", "render_init", "render_write", "depsgraph_update_pre", "depsgraph_update_post", "load_pre", "load_post", "save_pre", "save_post", "undo_pre", "undo_post", "redo_pre", "redo_post"):
            setattr(self, n, [])
    persistent = staticmethod(lambda f: f)
bpy.app = types.SimpleNamespace(version=VERSION, version_string="4.5.0 (b3D)", version_file=VERSION, version_cycle="release", background=False, binary_path="b3d", tempdir=tempfile.gettempdir() + os.sep, factory_startup=False, debug=False, build_hash=b"b3D", build_date=b"", handlers=_Handlers(), online_access=True, is_job_running=lambda *a: False,
    timers=types.SimpleNamespace(register=lambda f, first_interval=0, persistent=False: f(), unregister=lambda f: None, is_registered=lambda f: False), translations=types.SimpleNamespace(locale="ja_JP", pgettext=lambda s, c=None: s), ffmpeg=types.SimpleNamespace(supported=False), build_options=types.SimpleNamespace(cycles=True), driver_namespace={})
def _abspath(p, start=None, library=None):
    if p.startswith("//"):
        return os.path.join(start or os.path.dirname(S.raw["filepath"]) or os.getcwd(), p[2:])
    return os.path.expanduser(p)
bpy.path = types.SimpleNamespace(abspath=_abspath, relpath=lambda p, start=None: "//" + os.path.relpath(p, start or os.path.dirname(S.raw["filepath"]) or "."), basename=os.path.basename, ensure_ext=lambda p, e, case_sensitive=False: p if p.lower().endswith(e.lower()) else p + e, display_name_from_filepath=lambda p: os.path.splitext(os.path.basename(p))[0], display_name=lambda n, **k: n.replace("_", " "), clean_name=lambda n, replace="_": re.sub(r"[^\w\-.]", replace, n), native_pathsep=lambda p: p)
bpy.utils = types.SimpleNamespace(register_class=lambda c: note(f"add-ons have no interface here: {c.__name__} is not shown"), unregister_class=lambda c: None, register_classes_factory=lambda c: (lambda: None, lambda: None), user_resource=lambda t, path="", create=False: tempfile.gettempdir(), script_paths=lambda **k: [], resource_path=lambda t, **k: "", escape_identifier=lambda s: s.replace('"', '\\"'), previews=types.SimpleNamespace(new=dict), time_from_frame=lambda f: f, blend_paths=lambda **k: [], flip_name=lambda n: n, system_resource=lambda *a, **k: "")
bpy.props = types.SimpleNamespace(**{n + "Property": (lambda **k: k.get("default")) for n in ("Bool", "Int", "Float", "String", "Enum", "Pointer", "Collection", "BoolVector", "IntVector", "FloatVector")})
bpy.types = types.ModuleType("bpy.types")
for _c in (Object, Mesh, Curve, TextCurve, Light, Camera, Material, World, Image, Collection, Scene, Node, NodeTree, NodeList, Modifier, Constraint, FCurve, Keyframe, Action, MeshVertex, MeshEdge, MeshPolygon, MeshLoop, ID, RenderSettings, ViewLayer, Depsgraph, Context, Texture, Spline, Space, Region3D):
    setattr(bpy.types, _c.__name__, _c)
bpy.types.__dict__.update(BlendData=Data, SpaceView3D=Space, RegionView3D=Region3D, ShaderNodeTree=NodeTree, NodeSocket=Socket, PointLight=Light, SunLight=Light, SpotLight=Light, AreaLight=Light, bpy_struct=Bl, bpy_prop_collection=Coll, **{n: type(n, (), {}) for n in ("Operator", "Panel", "PropertyGroup", "Menu", "AddonPreferences", "UIList", "Header", "Armature", "Bone", "PoseBone", "GreasePencil", "NodeGroup", "GeometryNodeTree", "CompositorNodeTree")})
bpy.msgbus = types.SimpleNamespace(subscribe_rna=lambda **k: None, clear_by_owner=lambda o: None)
bpy_extras = types.ModuleType("bpy_extras")
def _cam_view(scene, o, co):
    p = o.matrix_world.normalized().inverted() @ Vector(co)
    f = o.data.view_frame(scene)
    z = -p.z
    w, h = abs(f[0].x), abs(f[0].y)
    if o.data.type == "ORTHO":
        a = scene.render.resolution_x / scene.render.resolution_y
        w = o.data.ortho_scale / 2 * min(a, 1)
        h = w / a
        return Vector((p.x / w / 2 + 0.5, p.y / h / 2 + 0.5, z))
    return Vector((p.x / (z * w) / 2 + 0.5, p.y / (z * h) / 2 + 0.5, z)) if z else Vector((0.5, 0.5, 0))
def _data_add(context, d, operator=None, name=None):
    o = bpy.data.objects.new(name or d.name, d)
    bpy.context.collection.objects.link(o)
    _select([o])
    LayerObjects()._pa(o)
    return o
bpy_extras.object_utils = types.SimpleNamespace(world_to_camera_view=_cam_view, object_data_add=_data_add, AddObjectHelper=object)
bpy_extras.io_utils = types.SimpleNamespace(axis_conversion=lambda **k: Matrix.Identity(3), ImportHelper=object, ExportHelper=object)
bpy_extras.image_utils = types.SimpleNamespace(load_image=lambda p, dirname="", **k: bpy.data.images.load(os.path.join(dirname, p)))
bpy_extras.node_shader_utils = types.SimpleNamespace()
bpy_extras.view3d_utils = types.SimpleNamespace()
addon_utils = types.ModuleType("addon_utils")
addon_utils.__dict__.update(modules=lambda **k: [], check=lambda n: (False, False), enable=lambda n, **k: None, disable=lambda n, **k: None)
for _n, _m in (("bpy", bpy), ("bpy.types", bpy.types), ("bpy.app", bpy.app), ("bpy.props", bpy.props), ("bpy.utils", bpy.utils), ("bpy.path", bpy.path), ("bpy.app.handlers", bpy.app.handlers), ("mathutils", mathutils), ("mathutils.geometry", geometry), ("mathutils.noise", noise_), ("mathutils.kdtree", kdtree), ("mathutils.bvhtree", bvhtree), ("bmesh", bmesh), ("bmesh.types", bmesh.types), ("bmesh.ops", bmesh.ops), ("gpu", gpu), ("gpu.types", gpu.types), ("bpy_extras", bpy_extras), ("bpy_extras.object_utils", bpy_extras.object_utils), ("bpy_extras.io_utils", bpy_extras.io_utils), ("bpy_extras.image_utils", bpy_extras.image_utils), ("addon_utils", addon_utils)):
    sys.modules[_n] = _m
bpy.__path__ = mathutils.__path__ = bmesh.__path__ = bpy_extras.__path__ = []

# ── running scripts ───────────────────────────────────────────────────
class Both(io.StringIO):
    pass
def run_code(code, label="スクリプト", name="<string>"):
    """a script is one step to undo; what it prints comes back"""
    out, mode = Both(), S.mode
    link.call("begin", {"label": label})
    _notes.clear()
    ok = False
    try:
        S.pull()
        g = {"__name__": "__main__", "__builtins__": builtins, "bpy": bpy}
        with contextlib.redirect_stdout(out):
            exec(compile(code, name, "exec"), g)
        S.flush()
        ok = True
    except BaseException as e:
        e._printed = out.getvalue()
        raise
    finally:
        if not ok:
            try:                                            # what was done until then stays, as in the original
                S.flush()
            except Exception:
                S.dirty.clear(), S.top.clear()
        for k in [k for k, v in S.local.items() if isinstance(v, dict) and "px" in v]:
            S.local[k].pop("px")
        link.call("end", {"ok": int(ok)})
    return out.getvalue()
def explain(e, code):
    tb = traceback.extract_tb(e.__traceback__)
    at = next((t.lineno for t in reversed(tb) if t.filename == "<string>"), getattr(e, "lineno", None))
    lines = code.splitlines()
    text = "".join(traceback.format_list([t for t in tb if t.filename == "<string>"]) + traceback.format_exception_only(type(e), e))
    return {"exception_type": type(e).__name__, "message": str(e), "line": at, "source": lines[at - 1].strip() if at and at <= len(lines) else None, "traceback": text}

# ── the commands of the Blender MCP servers ───────────────────────────
def r2(v): return [round(float(q), 2) for q in v]
def h_info(**k): return {"name": "b3D (Blender MCP compatible)", "addon_version": [2, 11, 0], "protocol_version": 23, "capabilities": sorted(n for n in HANDLERS), "blender_version": "4.5.0", "application": "b3D", "premium_generators": [], "premium_media": []}
def h_scene(**k):
    S.pull()
    o = list(bpy.context.scene.objects)
    return {"name": S.raw["name"], "object_count": len(o), "objects": [{"name": q.name, "type": q.type, "location": r2(q.location)} for q in o[:10]], "materials_count": len(S.raw["materials"])}
def h_object(name="", object_name="", **k):
    S.pull()
    o = bpy.data.objects.get(name or object_name)
    if not o:
        raise ValueError(f"Object not found: {name or object_name}")
    r = {"name": o.name, "type": o.type, "location": list(o.location), "rotation": list(o.rotation_euler), "scale": list(o.scale), "visible": o.visible_get(), "materials": [s.material.name for s in o.material_slots if s.material], "modifiers": [m.type for m in o.modifiers]}
    if o.type in ("MESH", "CURVE", "FONT"):
        p = [o.matrix_world @ Vector(c) for c in o.bound_box]
        r["world_bounding_box"] = [[min(q[i] for q in p) for i in range(3)], [max(q[i] for q in p) for i in range(3)]]
    if o.type == "MESH":
        c = o.data._d["counts"]
        r["mesh"] = {"vertices": c[0], "edges": c[1], "polygons": c[2]}
    return r
def h_shot(max_size=800, filepath=None, format="png", **k):
    if not filepath:
        raise ValueError("No filepath provided")
    S.pull()
    v = _view()
    w, h = v.get("size") or (960, 540)
    f = min(1.0, max_size / max(w, h))
    w, h = max(4, int(w * f)), max(4, int(h * f))
    st = v.get("shading", Shading().type)
    a = {"path": filepath, "width": w, "height": h, "style": {"RENDERED": "MATERIAL"}.get(st, st), "samples": 4, "overlay": 1}
    if v.get("eye"):
        a.update(eye=v["eye"], half=v["half"], ortho=v["ortho"])
    elif not S.raw["camera"]:
        r = Region3D()._v()
        a.update(eye=r["eye"], half=[0.6, 0.6 * h / w], ortho=0)
    S.op("render", **a)
    return {"success": True, "width": w, "height": h, "filepath": filepath, "method": "offscreen", "file": S.raw["filepath"], "scene": S.raw["name"], "scene_count": 1, "view": "CAMERA" if v.get("cam") else "PERSP"}
def h_exec(code="", **k):
    try:
        return {"executed": True, "result": run_code(code, "MCP: " + (next((l.strip("# ").strip() for l in code.splitlines() if l.strip()), "") or "script")[:40])}
    except Exception as e:
        raise RuntimeError(json.dumps(explain(e, code), ensure_ascii=False)) from None
def h_items(**k):
    S.pull()
    return {"items": [{"name": o.name, "type": o.type, "parent": o.parent.name if o.parent else None, "selected": o.select_get(), "visible": o.visible_get()} for o in bpy.context.scene.objects]}
def h_pick(x=0.5, y=0.5, **k):
    S.pull()
    v = Region3D()._v()
    e, (w, h) = Region3D()._m(), v["half"][:2]
    d = Vector(((x * 2 - 1) * w, (1 - y * 2) * h, -1))
    r = Scene().ray_cast(None, e @ Vector((d.x, d.y, 0)) if v["ortho"] else e.translation, e.to_3x3() @ (Vector((0, 0, -1)) if v["ortho"] else d))
    return {"object": r[4].name if r[0] else None, "location": list(r[1])}
def h_node(node_type="", type="", bl_idname="", **k):
    t = node_type or type or bl_idname
    d = S.ndef.get(t)
    if not d:
        raise ValueError(f"Unknown node type: {t}. b3D has: {', '.join(sorted(S.ndef))}")
    return {"bl_idname": t, "type": d["type"], "inputs": [{"name": i[0], "type": NIN[i[1]], "default": i[2:6] if i[1] in (6, 7) else i[2]} for i in d["in"]], "outputs": [{"name": q} for q in d["out"].split("|") if q], "properties": [{"identifier": p["key"], "items": p["items"].split("|") if p["items"] else [], "default": p["def"]} for p in d["p"]]}
def h_lookup(query="", path="", name="", **k):
    q = (query or path or name).strip()
    m = re.match(r"(?:bpy\.)?ops\.(\w+)(?:\.(\w+))?", q)
    if m:
        n = [o for o in sorted(OPS) if o.startswith(m[1] + "." + (m[2] or ""))]
        return {"query": q, "matches": [{"name": "bpy.ops." + o, "arguments": list(OPS[o].__code__.co_varnames[:OPS[o].__code__.co_argcount])} for o in n[:60]]}
    n = q.split(".")[-1].lower()
    r = []
    for c in vars(bpy.types).values():
        if isinstance(c, type):
            a = [x for x in dir(c) if x[0] != "_"]
            if c.__name__.lower() == n:
                return {"query": q, "type": c.__name__, "attributes": a}
            r += [f"{c.__name__}.{x}" for x in a if n and n in x.lower()]
    r += ["bpy.ops." + o for o in sorted(OPS) if n and n in o]
    return {"query": q, "matches": sorted(set(r))[:80], "modifiers": sorted(S.pars["modifiers"]), "constraints": sorted(S.pars["constraints"])}
def h_world(**k): S.pull(); return {"objects": len(S.raw["objects"]), "active": S.raw["active"], "frame": _frame(), "gen": S.raw["gen"]}
def off(what): return lambda **k: {"enabled": False, "message": f"{what} is not available in b3D."}
HANDLERS = {"ping": lambda **k: {"pong": True}, "get_addon_info": h_info, "get_scene_info": h_scene, "get_object_info": h_object, "get_viewport_screenshot": h_shot, "execute_code": h_exec, "list_scene_items": h_items, "pick_viewport_object": h_pick, "describe_node_type": h_node, "bpy_api_lookup": h_lookup, "drain_human_activity": lambda **k: {"events": [], "dropped": 0}, "get_world_state_snapshot": h_world, "get_telemetry_consent": lambda **k: {"consent": False}, "set_telemetry_consent": lambda **k: {"consent": False}}
for _n in ("polyhaven", "hyper3d", "sketchfab", "polypizza", "hunyuan3d", "tripo", "meshy", "worldlabs", "renderboy", "media", "rig"):
    HANDLERS[f"get_{_n}_status"] = off(_n)
def command(m):
    t = m.get("type")
    try:
        if t not in HANDLERS:
            return {"status": "error", "message": f"Unknown command type: {t}"}
        return {"status": "success", "result": HANDLERS[t](**(m.get("params") or {}))}
    except Exception as e:
        if not isinstance(e, (RuntimeError, ValueError)):
            traceback.print_exc()
        return {"status": "error", "message": str(e)}

class Server:
    """plain JSON over a socket on this computer only, one object after the other, as the MCP servers send it"""
    def __init__(self): self.sock = None
    def start(self, port):
        self.stop()
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        if os.name != "nt":
            s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            s.bind(("127.0.0.1", port))
        except OSError as e:
            s.close()
            raise RuntimeError(f"ポート {port} は使えません: {e.strerror}") from None
        s.listen(4)
        self.sock = s
        threading.Thread(target=self.loop, args=(s,), daemon=True).start()
        return s.getsockname()[1]
    def stop(self):
        if self.sock:
            s, self.sock = self.sock, None
            with contextlib.suppress(OSError):
                s.shutdown(socket.SHUT_RDWR)
            s.close()
    def loop(self, s):
        while self.sock is s:
            try:
                c, _ = s.accept()
            except OSError:
                break
            threading.Thread(target=self.client, args=(c,), daemon=True).start()
    def client(self, c):
        buf, dec = "", json.JSONDecoder()
        raw = b""
        link.send({"log": "MCP: 接続しました"})
        with c:
            while True:
                try:
                    d = c.recv(65536)
                except OSError:
                    break
                if not d:
                    break
                raw += d
                if len(raw) > 64 << 20 or raw.lstrip()[:1] not in (b"{", b""):       # a web page that tries its luck speaks HTTP
                    break
                try:
                    buf += raw.decode("utf-8")
                    raw = b""
                except UnicodeDecodeError:
                    continue
                while buf.strip():
                    buf = buf.lstrip()
                    try:
                        m, n = dec.raw_decode(buf)
                    except ValueError:
                        break
                    buf = buf[n:]
                    if not isinstance(m, dict):
                        return
                    q = queue.Queue()
                    link.events.put({"ev": "cmd", "m": m, "q": q})
                    try:
                        c.sendall(json.dumps(q.get(), ensure_ascii=False).encode("utf-8"))
                    except OSError:
                        return
                raw = b"" if not buf else raw
        link.send({"log": "MCP: 切断しました"})

# ── an MCP server of its own on stdio, for clients without the other one ──
TOOLS = [
    ("execute_blender_code", "Run Python in b3D. bpy, bmesh and mathutils follow Blender 4.5; what is missing raises an error that says what is there. Everything printed is returned.", {"code": {"type": "string", "description": "Python source"}}, ["code"]),
    ("get_scene_info", "Objects, types and places of the scene.", {}, []),
    ("get_object_info", "Details of one object: transform, bounds, materials, mesh counts.", {"object_name": {"type": "string"}}, ["object_name"]),
    ("get_viewport_screenshot", "A picture of the scene from the current view.", {"max_size": {"type": "integer", "default": 800}}, []),
    ("render_image", "Render through the scene camera with the path tracer and return the picture.", {"samples": {"type": "integer", "default": 64}, "max_size": {"type": "integer", "default": 960}, "filepath": {"type": "string", "description": "also keep the picture here"}}, []),
    ("bpy_api_lookup", "What of bpy exists here: an operator group such as bpy.ops.mesh, a type or part of a name.", {"query": {"type": "string"}}, ["query"]),
    ("describe_node_type", "Sockets and settings of a shader node.", {"node_type": {"type": "string"}}, ["node_type"])]
def mcp_call(name, a):
    if name in ("get_viewport_screenshot", "render_image"):
        fd, p = tempfile.mkstemp(suffix=".png")
        os.close(fd)
        try:
            if name[0] == "g":
                h_shot(int(a.get("max_size", 800)), p)
            else:
                S.pull()
                r = S.raw["set"]
                f = min(1.0, a.get("max_size", 960) / max(r["resolution_x"], r["resolution_y"]))
                S.op("render", path=p, width=int(r["resolution_x"] * f), height=int(r["resolution_y"] * f), samples=int(a.get("samples", 64)))
            with open(p, "rb") as f:
                b = f.read()
            if a.get("filepath"):
                with open(os.path.expanduser(a["filepath"]), "wb") as f:
                    f.write(b)
            return [{"type": "image", "data": b64(b), "mimeType": "image/png"}]
        finally:
            os.unlink(p)
    t = {"execute_blender_code": "execute_code"}.get(name, name)
    if name not in [q[0] for q in TOOLS]:
        raise ValueError(f"Unknown tool: {name}")
    r = HANDLERS[t](**a)
    return [{"type": "text", "text": (r["result"] or "(no output)") if t == "execute_code" else json.dumps(r, ensure_ascii=False, indent=1)}]
def mcp_line(line):
    try:
        m = json.loads(line)
    except ValueError:
        return {"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": "Parse error"}}
    if not isinstance(m, dict) or "id" not in m:
        return None
    t, p, r = m.get("method"), m.get("params") or {}, None
    if t == "initialize":
        r = {"protocolVersion": p.get("protocolVersion", "2025-06-18"), "capabilities": {"tools": {}}, "serverInfo": {"name": "b3d", "version": "1.0"}, "instructions": "b3D is a small modelling and rendering program with the Python interface of Blender 4.5."}
    elif t == "ping":
        r = {}
    elif t == "tools/list":
        r = {"tools": [{"name": n, "description": d, "inputSchema": {"type": "object", "properties": a, "required": q}} for n, d, a, q in TOOLS]}
    elif t == "tools/call":
        try:
            r = {"content": mcp_call(p.get("name"), p.get("arguments") or {}), "isError": False}
        except Exception as e:
            r = {"content": [{"type": "text", "text": str(e)}], "isError": True}
    if r is None:
        return {"jsonrpc": "2.0", "id": m["id"], "error": {"code": -32601, "message": f"Method not found: {t}"}}
    return {"jsonrpc": "2.0", "id": m["id"], "result": r}

# ── vroid: models of VRoid Studio 2 ───────────────────────────────────
class _PB:
    """a protobuf message without its description: [field, wire type, value] in their order; what is not touched is written back byte for byte"""
    __slots__ = ("f",)
    def __init__(self, raw=b""):
        self.f, i, n = [], 0, len(raw)
        def num(i):
            r = s = 0
            while True:
                if i >= n or s > 63:
                    raise ValueError("VRoid: damaged data")
                c = raw[i]
                r |= (c & 127) << s
                i, s = i + 1, s + 7
                if c < 128:
                    return r, i
        while i < n:
            k, i = num(i)
            w = k & 7
            if w == 0:
                v, i = num(i)
            else:
                if w == 2:
                    e, i = num(i)
                elif w in (1, 5):
                    e = 8 if w == 1 else 4
                else:
                    raise ValueError("VRoid: damaged data")
                if i + e > n or not k >> 3:
                    raise ValueError("VRoid: damaged data")
                v, i = raw[i:i + e], i + e
            self.f.append([k >> 3, w, v])
    @staticmethod
    def _num(n):
        o = bytearray()
        while n > 127:
            o.append(n & 127 | 128)
            n >>= 7
        o.append(n)
        return o
    def raw(self):
        o = bytearray()
        for f, w, v in self.f:
            o += self._num(f << 3 | w)
            if w == 0:
                o += self._num(v & (1 << 64) - 1)
            elif w == 2:
                v = v.raw() if isinstance(v, _PB) else v
                o += self._num(len(v))
                o += v
            else:
                o += v
        return bytes(o)
    def _sub(self, e):
        if not isinstance(e[2], _PB):
            e[2] = _PB(e[2])
        return e[2]
    def all(self, f): return [self._sub(e) for e in self.f if e[0] == f and e[1] == 2]
    def get(self, f, make=False):
        for e in self.f:
            if e[0] == f and e[1] == 2:
                return self._sub(e)
        if make:
            m = _PB()
            self.put(f, 2, m)
            return m
    def val(self, f, d=None): return next((e[2] for e in self.f if e[0] == f), d)
    def text(self, f):
        v = self.val(f, b"")
        return (v.raw() if isinstance(v, _PB) else v).decode("utf-8", "replace") if not isinstance(v, int) else ""
    def put(self, f, w, v):
        """in the place of the one that is there, or else in the order of the numbers"""
        for e in self.f:
            if e[0] == f:
                e[1], e[2] = w, v
                return
        self.f.insert(next((i for i, e in enumerate(self.f) if e[0] > f), len(self.f)), [f, w, v])
    def add(self, f, v): self.f.insert(next((i for i, e in enumerate(self.f) if e[0] > f), len(self.f)), [f, 2, v])
    def drop(self, f, m=None): self.f = [e for e in self.f if not (e[0] == f and (m is None or e[2] is m))]
    def num(self, f):
        v = self.val(f)
        return struct.unpack("<f", v)[0] if isinstance(v, bytes) and len(v) == 4 else float(v or 0)
    def set_num(self, f, x):                                 # a zero is not written
        if x:
            self.put(f, 5, struct.pack("<f", x))
        else:
            self.drop(f)

def _vr_id(m, f):
    """the 40 digits that a field points to"""
    r = m.get(f)
    return r.text(1) if r else ""

# the neutral base record that every custom item carries
_VR_BASE = "Co4CCAcSMTQ3YWZiOTEzZTk5OTQxMThiNGQxOTYzYzgwZmJiOWFkLmJhc2V0cmFuc2ZlcmFibGUiNkJhc2VfNDdhZmI5MTNlOTk5NDExOGI0ZDE5NjNjODBmYmI5YWQuYmFzZXRyYW5zZmVyYWJsZTIGIgRCYXNlOpYBCjZCYXNlXzQ3YWZiOTEzZTk5OTQxMThiNGQxOTYzYzgwZmJiOWFkLmJhc2V0cmFuc2ZlcmFibGUSKkluaXRpYWxJZC02NGFmY2NjZjllMjA0YWM3OGNmNGM4MjcwNTUwN2ZkYRowSW5pdGlhbFJldmlzaW9uLTgxOTNkYWI4MjZmYTRlNzk5ZjVmNDhhMTkxNmY4NGI4EhxUcmFuc2ZlcmFibGVUeXBlLkNvbW1vbi5CYXNlGpgBCgASABoAIgYKAhIAEgAqhQEiFA0AAABBFQAAQEEdAAAgQSUAACBBKlMKDxWamRk/LQAAyEE1AADIQhIZDc3MTL8VZmZmPx0K16M9LQAAyEE1AADIQhoUFWZmZj8dCtejPS0AAMhBNQAAyEIiDxVmZmY/LQAAyEE1AADIQjIQCAESBQ0AAMhCGgUNAADIQkIECgASAFIAMgAgAigC"
class VRoidPart:
    """one part of a model: a mapping of its settings to numbers, colours (r, g, b, a) and switches, and its pictures"""
    def __init__(self, model, group):
        self._m, self._g, self._keys, self._img = model, group, {}, {}
        self.name = "Hair" if group is None else group.text(2).rsplit(".", 1)[-1]
        if group is None:                                    # what all hair shares: main colour (OverlayColor), highlight (MaterialEmissionColor)
            return self._materials(model._d.get(3))
        own = {t.get(1).text(2): t for t in self._pieces()}
        for t in group.all(5):
            piece = own.get(t.text(2))
            if piece is None:
                continue
            body = piece.get(3)
            if t.val(3):                                     # a slider of the body or the face
                k = t.get(3).text(1)
                for e in body.get(5, True).all(2):
                    if e.text(1) == k:
                        self._name(self._keys, k, ("slider", e))
            at = {}
            for f in (2, 3, 5, 9):
                for e in (body.get(2) or _PB()).all(f):
                    at[f, e.text(1)] = e
            for e in [t] + (t.get(9) or _PB()).all(2):       # what it names, itself or in a list
                k = re.sub(r"^(BlendShape_BlendShape\.[^.]+\.|Level\d+[A-Za-z]*_)", "", e.text(1))
                for f, to, kind in ((4, 2, "color"), (5, 3, "slider"), (6, 5, "image"), (7, 9, "flag"), (8, 3, "slider")):
                    if e.val(f) and (to, _vr_id(e, f)) in at:
                        self._bind(k, kind, body, at[to, _vr_id(e, f)])
        for piece in own.values():                           # a part without a list, such as hair: what its materials name
            body = piece.get(3)
            if group.all(5) or not body.get(2):
                continue
            self._materials(body)
    def _materials(self, body):
        at = {(f, e.text(1)): e for f in (2, 3, 5) for e in body.get(2).all(f)}
        for f, to, kind in ((2, 2, "color"), (3, 3, "slider"), (5, 5, "image")):
            label = {}
            for mt in body.get(2).all(1):
                for e in mt.all({2: 10, 3: 11}.get(f, 99)):
                    for x in e.f:
                        for i in re.findall(rb"[0-9a-f]{40}", x[2].raw() if isinstance(x[2], _PB) else x[2]) if x[0] == 2 else ():
                            label.setdefault(i.decode(), "Material" + e.text(1))
            for (g, i), e in at.items():
                if g == f:
                    self._bind(label.get(i) or {2: "OverlayColor", 3: "Value", 5: "MainImage"}[f], kind, body, e)
    def _bind(self, k, kind, body, r):
        if kind == "image":
            self._name(self._img, k, (body, r))
        else:
            self._name(self._keys, k, (kind if kind != "slider" else "value", r))
    @staticmethod
    def _name(d, k, v):
        n, i = k, 2
        while n in d:                                        # the same setting of the next layer
            n, i = f"{k}#{i}", i + 1
        d[n] = v
    def _pieces(self):
        want = [r.text(2) for r in self._g.all(4)]
        return [t for w in want for t in self._m._d.all(4) if t.get(1).text(2) == w]
    @property
    def preset(self): return self._g.get(1).text(4) if self._g else ""
    def keys(self): return list(self._keys)
    def __iter__(self): return iter(self._keys)
    def __len__(self): return len(self._keys)
    def __contains__(self, k): return k in self._keys
    def items(self): return [(k, self[k]) for k in self._keys]
    def __repr__(self): return f"<VRoidPart {self.name}: {len(self._keys)} settings, {len(self._img)} pictures>"
    def _at(self, d, k):
        if k not in d:
            raise KeyError(f"{self.name} has no '{k}'. It has: {', '.join(d)}")
        return d[k]
    def __getitem__(self, k):
        kind, r = self._at(self._keys, k)
        if kind == "color":
            c = r.get(3) or _PB()
            return tuple(c.num(i) for i in (1, 2, 3, 4))
        return bool(r.val(3)) if kind == "flag" else r.num(2 if kind == "slider" else 3)
    def __setitem__(self, k, v):
        kind, r = self._at(self._keys, k)
        if kind == "color":
            if isinstance(v, str):                           # "#e8b9b4"
                h = v.lstrip("#")
                v = [int(h[i:i + 2], 16) / 255 for i in range(0, len(h), 2)]
            c, v = _PB(), list(v) + [1.0] * (4 - len(v))
            for i in range(4):
                c.set_num(i + 1, float(v[i]))
            r.put(3, 2, c)
        elif kind == "flag":
            if v:
                r.put(3, 0, 1)
            else:
                r.drop(3)
        else:
            r.set_num(2 if kind == "slider" else 3, float(v))
    def update(self, *a, **k):
        for n, v in dict(*a, **k).items():
            self[n] = v
    def place(self, bone=None, location=None, rotation=None, scale=None):
        """where an accessory sits: a bone such as J_Bip_C_Head, metres from it (x to the right hand, y up, z to the front), degrees (x, y, z), a size"""
        for t in self._pieces():
            at = t.get(3).get(4)
            at = at and at.get(1) and at.get(1).get(2) and at.get(1).get(2).get(1)
            if not at:
                continue
            if bone:
                at.put(1, 2, bone.encode())
            m = at.get(2, True)
            if rotation is not None:                         # Unity's order: z, x, y
                a = [math.radians(v) / 2 for v in rotation]
                (sx, sy, sz), (cx, cy, cz) = map(math.sin, a), map(math.cos, a)
                rotation = (cy * sx * cz + sy * cx * sz, sy * cx * cz - cy * sx * sz, cy * cx * sz - sy * sx * cz, cy * cx * cz + sy * sx * sz)
            if scale is not None and not hasattr(scale, "__len__"):
                scale = (scale,) * 3
            for f, v in ((1, location), (2, rotation), (3, scale)):
                if v is not None:
                    c = _PB()
                    for i, x in enumerate(v):
                        c.set_num(i + 1, float(x))
                    m.put(f, 2, c)
    @property
    def images(self): return list(self._img)
    def _png(self, k):
        """the message that holds the bytes of a picture, and the field"""
        body, r = self._at(self._img, k)
        src = r.get(5)
        ref = src.get(1).text(2) if src and src.get(1) else ""
        for e in (body.get(6) or _PB()).all(1):
            if e.text(1) == ref:
                return e, 2
        def find(m, d):                                      # layers: the lowest one that has a picture
            for e in m.f:
                if e[1] == 2:
                    v = e[2]
                    if isinstance(v, bytes) and v[:4] == b"\x89PNG":
                        return m, e[0]
                    if d and len(v if isinstance(v, bytes) else v.raw()) > 60:
                        try:
                            x = find(v if isinstance(v, _PB) else m._sub(e), d - 1)
                        except (ValueError, UnicodeDecodeError):
                            continue
                        if x:
                            return x
        x = find(r, 7)
        if x:
            return x
        raise KeyError(f"{self.name}: '{k}' is a picture of VRoid Studio itself, which is not in the file")
    def image(self, k):
        """the PNG file of a picture"""
        m, f = self._png(k)
        return m.val(f)
    def set_image(self, k, png):
        """png: bytes or a path.  Of the same size as the old one, or VRoid Studio stretches it"""
        if not isinstance(png, (bytes, bytearray)):
            with open(png, "rb") as h:
                png = h.read()
        if png[:4] != b"\x89PNG":
            raise ValueError("a PNG is needed")
        m, f = self._png(k)
        m.put(f, 2, bytes(png))
    def save(self, path, name="", thumbnail=None):
        """as a custom item of VRoid Studio (.vroidcustomitem), which its import button and VRoid.put read"""
        import uuid, zipfile
        if self._g is None:
            raise ValueError("Hair is only the shared colours. Save HairFront, HairBack and so on")
        ids, out = {}, []
        for t in self._pieces():
            ids[t.get(1).text(2)] = ("user_VRoid_CustomItem_%s.transferable" % uuid.uuid4().hex, "user/VRoid/CustomItem/%s.transferable" % uuid.uuid4().hex)
        gid = "user_VRoid_CustomItem_%s.transferablegroup" % uuid.uuid4().hex
        gname = "user/VRoid/CustomItem/%s.transferablegroup" % uuid.uuid4().hex
        g = _PB(self._g.raw())
        g.get(1).put(2, 2, gid.encode())
        g.get(1).put(4, 2, gname.encode())
        g.f = [e for e in g.f if not (e[0] == 4 and _PB(e[2] if isinstance(e[2], bytes) else e[2].raw()).text(2) not in ids)]
        for r in g.all(4) + g.all(5):
            if r.text(2) in ids:
                r.put(2, 2, ids[r.text(2)][0].encode())
        for t in self._pieces():
            c = _PB(t.raw())
            i, n = ids[c.get(1).text(2)]
            c.get(1).put(2, 2, i.encode())
            c.get(1).put(4, 2, n.encode())
            out.append((i, c.raw()))
        meta = json.loads(self._m._meta)
        meta = {k: v for k, v in meta.items() if k.startswith(("metaData", "updateVroid", "baseModel", "avatarCat"))}
        item = {"customItemMetaDataVersion": 4, "customItemSchemaVersion": 2, "customItemBinEncodingVersion": 1, "rootTransferableGroupResourceName": gname, "rootTransferableGroupId": gid,
                "rootTransferableGroupRevision": g.get(1).get(7).text(3) if g.get(1).get(7) else "", "rootTransferableGroupTypeId": g.text(2), "displayName": name}
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("meta.json", json.dumps(meta, separators=(",", ":")))
            z.writestr("v1customitem/meta.json", json.dumps(item, separators=(",", ":"), ensure_ascii=False))
            for i, raw in out:
                z.writestr("v1customitem/transferables/" + i, raw)
            z.writestr("v1customitem/transferablegroups/" + gid, g.raw())
            z.writestr("v1customitem/basetransferable.basetransferable", base64.b64decode(_VR_BASE))
            z.writestr("thumbnails/thumbnail.png", thumbnail or self._m._thumb() )

class VRoid:
    """a .vroid file.  m = VRoid(path); m["Tops"]["ArmLong"] = 20; m["Tops"].set_image("MainImage", "knit.png"); m.save(path)"""
    def __init__(self, path):
        import zipfile
        self.path = path
        with zipfile.ZipFile(path) as z:
            self._files = {i.filename: z.read(i) for i in z.infolist()}
        if "v1model/data.bin" not in self._files:
            raise ValueError("not a model of VRoid Studio 1 or 2: " + str(path))
        self._meta = self._files["meta.json"]
        self._d = _PB(self._files["v1model/data.bin"])
    def _thumb(self):
        return base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNgYGBgAAAABQABpfZFQAAAAABJRU5ErkJggg==")
    @property
    def parts(self):
        d = {}
        for g in self._d.all(5):
            VRoidPart._name(d, g.text(2).rsplit(".", 1)[-1], g)
        return d
    def __iter__(self): return iter(["Hair", *self.parts])
    def __contains__(self, name): return name == "Hair" or name in self.parts
    def __getitem__(self, name):
        p = self.parts
        if name == "Hair":
            return VRoidPart(self, None)
        if name not in p:
            raise KeyError(f"no part '{name}'. It has: {', '.join(p)}")
        return VRoidPart(self, p[name])
    def _forget(self, name):
        """takes a part away, and its pieces when no other part needs them"""
        g = self.parts.get(name)
        if g is not None:
            self._d.drop(5, g)
            used = {r.text(2) for x in self._d.all(5) for r in x.all(4)}
            for t in self._d.all(4):
                if t.get(1).text(2) not in used:
                    self._d.drop(4, t)
    remove = _forget
    def put(self, part, another=False):
        """a part of another model, or the path of a .vroidcustomitem, in the place of the one of its kind;
        another: beside it, for accessories"""
        if not isinstance(part, VRoidPart):
            import zipfile
            with zipfile.ZipFile(part) as z:
                l = [(i.filename, z.read(i)) for i in z.infolist()]
            pieces = [_PB(b) for n, b in l if n.endswith(".transferable")]
            group = _PB(next(b for n, b in l if n.endswith(".transferablegroup")))
        else:
            pieces, group = [_PB(t.raw()) for t in part._pieces()], _PB(part._g.raw())
        name = group.text(2).rsplit(".", 1)[-1]
        if another:                                          # with numbers of its own
            import uuid
            new = {}
            for t in pieces + [group]:
                h, i = t.get(1), uuid.uuid4().hex
                new[h.text(2)] = f"user_VRoid_CustomItem_{i}.transferable" + ("group" if t is group else "")
                h.put(2, 2, new[h.text(2)].encode())
                h.put(4, 2, f"user/VRoid/CustomItem/{i}.transferable{'group' if t is group else ''}".encode())
            for r in group.all(4) + group.all(5):
                if r.text(2) in new:
                    r.put(2, 2, new[r.text(2)].encode())
        else:
            self._forget(name)
        have = {t.get(1).text(2) for t in self._d.all(4)}
        for t in pieces:
            if t.get(1).text(2) not in have:
                self._d.add(4, t)
        self._d.add(5, group)
        return VRoidPart(self, group)
    def save(self, path=None):
        import zipfile
        path = path or self.path
        self._files["v1model/data.bin"] = self._d.raw()
        tmp = str(path) + ".part"
        with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
            for n, b in self._files.items():
                z.writestr(n, b)
        os.replace(tmp, path)
    def dump(self): return {n: dict(self[n].items()) for n in self}
    def apply(self, d):
        """{"Tops": {"ArmLong": 20}, ...}, as dump gives it"""
        for n, s in d.items():
            self[n].update(s)
_vroid_mod = types.ModuleType("vroid", "models of VRoid Studio: read, change, take apart and put together. Sliders go from 0 to 1 for the body and the face, from 0 to 100 for clothes, and may go beyond")
_vroid_mod.VRoid, _vroid_mod.VRoidPart, _vroid_mod.open, _vroid_mod._PB = VRoid, VRoidPart, VRoid, _PB
sys.modules["vroid"] = _vroid_mod

def main():
    global link
    link = Link()
    d = link.call("defs")
    S.pars, S.defaults = {}, {}
    for w in ("modifiers", "constraints"):
        S.pars[w], S.defaults[w] = {}, {}
        for t in d[w]:
            q = {}
            for i, p in enumerate(t["p"]):
                q.setdefault(p["key"], []).insert(0, (i, p))
                b = re.sub(r"\[\d\]$", "", p["key"])
                if b != p["key"]:
                    q.setdefault(b, []).append((i, p))
            S.pars[w][t["id"]] = q
            S.defaults[w][t["id"]] = [p["def"] for p in t["p"]] + [0.0] * (14 - len(t["p"]))
    S.ndef = {n["id"]: n for n in d["nodes"]}
    S.pull()
    srv = Server()
    link.send({"log": "ready"})
    while True:
        e = link.events.get()
        k = e["ev"]
        try:
            if k == "cmd":
                e["q"].put(command(e["m"]))
            elif k == "mcp":
                r = mcp_line(e["line"])
                if r is not None:
                    link.send({"out": json.dumps(r, ensure_ascii=False)})
            elif k == "serve":
                p = srv.start(int(e.get("port", 9876)))
                link.send({"log": f"MCP: ポート {p} で待っています", "port": p})
            elif k == "stop":
                srv.stop()
                link.send({"log": "MCP: 停止しました", "port": 0})
            elif k == "run":
                name = e.get("name", "")
                code = e["code"]
                sys.argv = e.get("argv") or ["b3d"]          # the whole command line, as in Blender: a script's own arguments follow "--"
                g = None
                try:
                    out = run_code(code, name or "スクリプト")
                    link.send({"done": 1, "text": out})
                except SystemExit as x:
                    link.send({"done": 1 if not x.code else 0, "text": getattr(x, "_printed", "") + (f"{x.code}\n" if x.code else "")})
                except BaseException as x:
                    link.send({"done": 0, "text": getattr(x, "_printed", "") + explain(x, code)["traceback"]})
            elif k == "quit":
                return
        except Exception as x:
            link.send({"log": f"{x}"})
            if k == "cmd":
                e["q"].put({"status": "error", "message": str(x)})

if __name__ == "__main__":
    main()
