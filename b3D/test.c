/*
 * b3D
 * Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
 *
 * test.c - the engine against known volumes, light and files.  Run by "make test" with ASan and UBSan:
 * unit GROUP DIR [seed or program].
 */
#include "scene.c"
static int g_bad, g_n;
static const char *g_dir = ".";
#define OK(c, ...) do { g_n++; if (!(c)) { g_bad++; printf("test.c:%d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)
static int near_(double a, double b, double tol) {
  return fabs(a - b) <= tol * fmax(1, fabs(b));
}
static double volume(const PMesh *m) {
  double v = 0;
  FOR(f, m->nf) v += vdot(pm_center(m, f), pm_area(m, f)) / 6;
  return v;
}
/* closed: every edge has two faces that run along it in opposite ways */
static int closed(const PMesh *m) {
  Adj a = adj_make(m);
  int bad = 0;
  FOR(e, m->ne) {
    if (EN_(&a, e) != 2) bad++;
    else bad += m->c[a.ec[a.eo[e]]] == m->c[a.ec[a.eo[e] + 1]];
  }
  adj_free(&a);
  return !bad;
}
static void solid(int line, PMesh *m, double vol, double tol) {
  double v = volume(m);
  OK(closed(m), "line %d: not closed", line);
  OK(near_(v, vol, tol), "line %d: volume %.6f, not %.6f", line, v, vol);
  FOR(i, m->nv) if (!isfinite(m->v[i].x + m->v[i].y + m->v[i].z)) {
      OK(0, "line %d: vertex %d is not a number", line, i);
      break;
    }
}
static PMesh *linked(PMesh *m) {
  pm_link(m, NULL, NULL);
  return m;
}
#define CUBE linked(prim_cube(2))
#define BALL linked(prim_sphere(32, 16, 1))
static void mop(int line, PMesh *m, const char *op, const char *arg) {
  char err[300] = "";
  J *j = arg ? j_parse(arg, strlen(arg), err, sizeof err) : NULL;
  OK(mesh_op(m, op, j, err, sizeof err), "line %d: %s: %s", line, op, err);
  j_free(j);
}
#define OP(m, op, arg) mop(__LINE__, m, op, arg)
/* the whole mesh selected, one operation, the volume */
static void one(int line, PMesh *m, const char *op, const char *arg, double vol, double tol) {
  pm_sel_all(m, 1);
  mop(line, m, op, arg);
  solid(line, m, vol, tol);
  pm_free(m);
}
#define ONE(m, op, arg, vol, tol) one(__LINE__, m, op, arg, vol, tol)
static void run_(int line, Scene *s, const char *op, const char *arg) {
  char err[300] = "";
  J *j = arg ? j_parse(arg, strlen(arg), err, sizeof err) : NULL;
  Buf out = {0};
  OK(scene_op(s, op, j, &out, err, sizeof err), "line %d: %s: %s", line, op, err);
  j_free(j), free(out.p);
}
#define DO(s, op, arg) run_(__LINE__, s, op, arg)

static void t_mesh(void) {
  const double r = .2, L = 2 - 2 * r;
  PMesh *m = BALL, *c;
  const double ball = volume(m);
  pm_free(m);
  solid(__LINE__, m = CUBE, 8, 1e-12);
  FOR(k, 8) {                                                /* one edge, two that meet, corners */
    unsigned char *mk = xalloc((size_t)m->ne + 1);
    int seg = k % 4 + 1;
    c = pm_copy(m), mk[0] = 1, mk[1] = k > 3;
    pm_bevel(c, mk, .3, seg, .5, 0, 1);
    OK(closed(c) && volume(c) < 8 && volume(c) > 7.6, "bevel of %d edges, %d steps: %g", 1 + (k > 3), seg, volume(c));
    pm_free(c), free(mk);
  }
  ONE(CUBE, "bevel", "{\"offset\":0.2,\"segments\":1}", 8 - 12 * (r * r / 2) * L - 8 * (r * r * r * 5 / 6), 1e-9);
  ONE(CUBE, "bevel", "{\"offset\":0.2,\"segments\":16}", L * L * L + 6 * L * L * r + 12 * L * M_PI * r * r / 4 + 4 / 3. * M_PI * r * r * r, 1e-3);
  ONE(CUBE, "solidify", "{\"thickness\":0.1}", 8 - 1.8 * 1.8 * 1.8, 1e-6);
  ONE(CUBE, "bisect", "{\"no\":[0,0,1],\"clear_outer\":1,\"fill\":1}", 4, 1e-9);
  ONE(CUBE, "bisect", "{\"no\":[0.3,0.2,1],\"clear_inner\":1,\"fill\":1}", 4, 1e-9);
  ONE(CUBE, "subdivide", "{\"number_cuts\":3}", 8, 1e-9);
  ONE(CUBE, "inset", "{\"thickness\":0.2,\"use_individual\":1}", 8, 1e-9);
  ONE(CUBE, "poke", "{\"offset\":0.2}", 8 + 6 * 4 * .2 / 3, 1e-9);
  ONE(CUBE, "symmetrize", "{}", 8, 1e-9);
  ONE(CUBE, "triangulate", NULL, 8, 1e-9);
  ONE(CUBE, "convex_hull", "{}", 8, 1e-9);
  ONE(CUBE, "remesh", "{\"voxel_size\":0.1}", 8, .03);
  ONE(BALL, "decimate", "{\"ratio\":0.3}", ball, .05);
  ONE(BALL, "convex_hull", "{}", ball, 1e-5);
  ONE(BALL, "remesh", "{\"voxel_size\":0.1}", 4 / 3. * M_PI, .05);
  ONE(BALL, "tris_convert_to_quads", NULL, ball, 1e-4);
  ONE(linked(prim_torus(96, 48, 1, .25)), "triangulate", NULL, 2 * M_PI * M_PI * .0625, .01);
  ONE(linked(prim_cone(128, 1, 0, 2, 1)), "triangulate", NULL, 2 * M_PI / 3, .002);
  c = CUBE;                                                  /* push one side out by one */
  FOR(f, c->nf) if (pm_normal(c, f).z > .9) c->ff[f] |= SEL;
  pm_flush(c, 2), pm_extrude(c);
  FOR(i, c->nv) if (c->vf[i] & SEL) c->v[i].z += 1;
  solid(__LINE__, c, 12, 1e-9);
  OP(c, "delete", "{\"type\":\"FACE\"}");
  OK(!closed(c), "a face is gone");
  OP(c, "select_non_manifold", NULL), OP(c, "edge_face_add", NULL);
  solid(__LINE__, c, 12, 1e-9);
  pm_sel_all(c, 1), OP(c, "flip_normals", NULL);
  OK(near_(volume(c), -12, 1e-9), "turned inside out");
  OP(c, "normals_make_consistent", NULL);
  solid(__LINE__, c, 12, 1e-9);
  pm_free(c);
  c = CUBE, OP(c, "loopcut", "{\"edge\":0,\"cuts\":2}");
  OK(c->nv == 16 && c->nf == 14, "loop cut: %d %d", c->nv, c->nf);
  solid(__LINE__, c, 8, 1e-9);
  pm_free(c);
  c = CUBE;
  FOR(f, c->nf) if (fabs(pm_normal(c, f).z) > .9) c->ff[f] |= SEL;
  pm_flush(c, 2), OP(c, "delete", "{\"type\":\"ONLY_FACE\"}");
  OP(c, "select_non_manifold", NULL), OP(c, "bridge_edge_loops", NULL);
  OK(c->nf == 8 && near_(volume(c), 0, 1e-9), "a tube with a second wall inside: %d faces, %g", c->nf, volume(c));
  pm_free(c), pm_free(m);
}

static void t_mods(void) {
  static const struct { const char *id; int par; double v, vol, tol; } want[] = { { "MIRROR", -1, 0, 0, 0 }, { "SOLIDIFY", 0, .1, 1.307180, 1e-5 }, { "BEVEL", -1, 0, 8 - 12 * .005 * 1.8 - 8 * (.001 * 5 / 6), 1e-6 } };
  Scene *s = scene_new(1);
  PMesh *p = linked(prim_sphere(64, 32, .9));
  int id, path;
  Data *d;
  Obj *o = add_mesh_obj(s, "ball", p);
  o->loc[0] = 9;
  id = o->id;
  d = data_add(s, D_CURVE, "path"), path = d->id;
  {
    Spline sp = { 1, 0, 0, 4, 0, 0 };
    PUSH(sp.p, sp.n, ((BP) { v3(-3, 0, 0), v3(-4, 0, 0), v3(-2, 1, 0), 0, 1, 1, 0, 0 }));
    PUSH(sp.p, sp.n, ((BP) { v3(3, 0, 0), v3(2, -1, 0), v3(4, 0, 0), 0, 1, 1, 0, 0 }));
    PUSH(d->sp, d->nsp, sp);
  }
  d->dim3 = 1, d->bevel = .2, d->caps = 1;
  path = obj_add(s, "path", path)->id;
  FOR(k, n_mod_def) {                                        /* each on the cube: numbers stay numbers */
    Mod *q;
    o = obj_named(s, "Cube"), o->nmod = 0;
    q = mod_add(o, k, 0);
    if (!strcmp(mod_def[k].id, "BOOLEAN") || !strcmp(mod_def[k].id, "SHRINKWRAP")) q->obj = id;
    if (!strcmp(mod_def[k].id, "CURVE")) q->obj = path;
    FOR(i, (int)COUNT(want)) if (!strcmp(want[i].id, mod_def[k].id) && want[i].par >= 0) q->v[want[i].par] = want[i].v;
    scene_update(s);
    o = obj_named(s, "Cube");
    OK(o->ev && o->ev->nv > 0, "%s leaves nothing", mod_def[k].id);
    if (!o->ev) continue;
    FOR(i, o->ev->nv) if (!isfinite(o->ev->v[i].x + o->ev->v[i].y + o->ev->v[i].z)) {
        OK(0, "%s: not a number", mod_def[k].id);
        break;
      }
    FOR(i, (int)COUNT(want)) if (!strcmp(want[i].id, mod_def[k].id) && want[i].tol) solid(__LINE__, o->ev, want[i].vol, want[i].tol);
  }
  solid(__LINE__, obj_named(s, "path")->ev, volume(obj_named(s, "path")->ev), 1e-9);
  o = obj_named(s, "Cube"), o->nmod = 0;
  mod_add(o, type_find(mod_def, n_mod_def, "BOOLEAN"), 0)->obj = id;
  obj_get(s, id)->loc[0] = 0;
  scene_update(s);
  solid(__LINE__, obj_named(s, "Cube")->ev, 8 - volume(p), 1e-4);           /* a hollow in the middle */
  FOR(k, 2) FOR(i, 3) {
    fc_key(anim_curve(s, O_OBJ, obj_named(s, "Cube")->id, "location", 2, 1), 1 + 10 * k, 5 * k, 1);
    scene_frame(s, 6);
  }
  OK(near_(obj_named(s, "Cube")->loc[2], 2.5, 1e-9), "halfway: %g", obj_named(s, "Cube")->loc[2]);
  scene_free(s);
}

static void t_files(void) {
  static const char *const ext[] = { "b3d", "glb", "obj", "stl", "ply" };
  char p[600], err[300] = "";
  Scene *s = scene_new(1), *q;
  DO(s, "add", "{\"type\":\"torus\",\"location\":[3,0,1]}");
  DO(s, "shade_smooth", "{}");
  FOR(i, (int)COUNT(ext)) {
    double v = 0, w = 0;
    snprintf(p, sizeof p, "%s/f.%s", g_dir, ext[i]);
    OK(scene_export(s, p, 0, err, sizeof err), "%s: %s", ext[i], err);
    q = scene_open(p, err, sizeof err);
    OK(q != NULL, "%s: %s", ext[i], err);
    if (!q) continue;
    scene_update(s), scene_update(q);
    FOR(k, s->no) if (s->o[k].ev) v += volume(s->o[k].ev);
    FOR(k, q->no) if (q->o[k].ev) w += volume(q->o[k].ev);
    OK(near_(v, w, 1e-4), "%s: volume %g becomes %g", ext[i], v, w);
    if (!i) {
      Buf a = {0}, b = {0};
      scene_text(&a, s, 1), scene_text(&b, q, 1);
      const char *x, *y;
      int z = 0;
      FOR(k, 2) for (char *q = k ? b.p : a.p; (q = strstr(q, "\"gen\":")); ) for (q += 6; isdigit((unsigned char)*q); q++) memmove(q, q + 1, strlen(q)), q--;      /* counters */
      x = strstr(a.p, "\"active\""), y = strstr(b.p, "\"active\"");
      while (x && y && x[z] && x[z] == y[z]) z++;
      OK(x && y && x[z] == y[z], "a saved scene is another one: %.60s / %.60s", x + MAX(z - 20, 0), y + MAX(z - 20, 0));
      free(a.p), free(b.p);
    }
    scene_free(q);
  }
  scene_free(s);
}

/* small files: nothing is lost but digits below 24 bits of big meshes; files of older versions still open */
static void t_small(void) {
  char p[600], err[300] = "";
  Scene *s = scene_new(0), *q[3];
  Buf old = {0};
  size_t n = 0;
  unsigned char *f;
  int big, small;
  big = add_mesh_obj(s, "big", prim_sphere(96, 64, 1.7))->data, small = add_mesh_obj(s, "small", prim_grid(5, 7, 1, 1))->data;
  FOR(k, 2) {
    PMesh *m = data_get(s, k ? small : big)->m;
    pm_link(m, NULL, NULL), pm_uv_on(m), pm_col_on(m);
    FOR(i, m->nv) m->v[i].x += sin(i * 12.9) * .01, m->vf[i] = (unsigned char)(i % 3 == 0);
    FOR(i, m->nc) m->uv[i] = v2(sin(i), 1. / (i + 1));
    FOR(i, m->nc * 4) m->col[i] = (float)fabs(sin(i));
    FOR(i, m->ne) m->e[i].crease = i % 5 ? 0 : .3f;
  }
  scene_text(&old, s, 1);
  snprintf(p, sizeof p, "%s/old.b3d", g_dir);
  OK(file_write(p, old.p, old.n), "%s", p);
  q[0] = scene_open(p, err, sizeof err);
  FOR(k, 2) {                                                /* saved, and saved once more */
    snprintf(p, sizeof p, "%s/small%d.b3d", g_dir, k);
    OK(scene_save(k ? q[1] : s, p, err, sizeof err), "%s", err);
    q[1 + k] = scene_open(p, err, sizeof err);
    OK(q[1 + k] != NULL, "%s", err);
    if (!q[1 + k]) return;
  }
  f = file_read(p, &n);
  OK(f && n && n * 2 < old.n, "%zu bytes of %zu", n, old.n);
  FOR(k, 3) FOR(w, 2) {
    const PMesh *a = data_get(k == 2 ? q[1] : s, w ? small : big)->m, *b = data_get(q[k], w ? small : big)->m;
    double d = 0;
    OK(a->nv == b->nv && a->nf == b->nf && a->nc == b->nc && a->ne == b->ne && b->uv && b->col, "file %d, mesh %d: other counts: %d %d %d %d, %d %d %d %d, %d %d", k, w, a->nv, a->nf, a->nc, a->ne, b->nv, b->nf, b->nc, b->ne, b->uv != NULL, b->col != NULL);
    if (a->nv != b->nv || a->nc != b->nc || a->ne != b->ne || a->nf != b->nf || !b->uv || !b->col) continue;
    FOR(i, a->nv) d = fmax(d, fabs(a->v[i].x - b->v[i].x) + fabs(a->v[i].y - b->v[i].y) + fabs(a->v[i].z - b->v[i].z));
    OK(k == 1 && !w ? d > 0 && d < 3e-7 : d == 0, "file %d, mesh %d: points are off by %g", k, w, d);
    OK(!memcmp(a->uv, b->uv, sizeof(V2) * (size_t)a->nc) && !memcmp(a->col, b->col, 16 * (size_t)a->nc) && !memcmp(a->c, b->c, 4 * (size_t)a->nc) && !memcmp(a->fo, b->fo, 4 * (size_t)a->nf + 4) && !memcmp(a->vf, b->vf, (size_t)a->nv) &&
       !memcmp(a->fm, b->fm, 2 * (size_t)a->nf) && !memcmp(a->ff, b->ff, (size_t)a->nf), "file %d, mesh %d: other numbers", k, w);
    n = 0;
    FOR(i, a->ne) n += a->e[i].a != b->e[i].a || a->e[i].b != b->e[i].b || a->e[i].f != b->e[i].f || a->e[i].crease != b->e[i].crease;
    OK(!n, "file %d, mesh %d: %zu other edges", k, w, n);
  }
  free(f), free(old.p), scene_free(s);
  FOR(k, 3) scene_free(q[k]);
}

/* damaged files: anything but a crash */
static void t_broken(unsigned seed) {
  static const char *const ext[] = { "b3d", "glb", "obj", "stl", "ply", "png", "hdr", "b3d" };     /* the last one: not compressed, so that damage gets past the checksum */
  char p[600], err[300];
  Scene *s = scene_new(1), *q;
  uint32_t r = seed * 2654435761u + 1;
#define RND rnd_(&r)
  DO(s, "add", "{\"type\":\"ico_sphere\",\"subdivisions\":1}");
  FOR(i, (int)COUNT(ext)) {
    size_t n = 0;
    char *f;
    snprintf(p, sizeof p, "%s/b%u.%s", g_dir, seed, ext[i]);
    if (i < 5) OK(scene_export(s, p, 0, err, sizeof err), "%s: %s", ext[i], err);
    else if (i == 7) {
      Buf t = {0};
      scene_text(&t, s, 2);
      file_write(p, t.p, t.n), free(t.p);
    }
    else if (i == 5) {
      unsigned char px[16 * 16 * 4];
      FOR(k, (int)sizeof px) px[k] = (unsigned char)RND;
      png_save(p, px, 16, 16);
    }
    else {
      static const char h[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\nabcdefghijklmnop";
      file_write(p, h, sizeof h - 1);
    }
    f = (char *)file_read(p, &n);
    OK(f && n, "%s was not written", p);
    if (!f) continue;
    FOR(k, 60) {
      char *g = xdup(f, n + 1);
      size_t m = n;
      FOR(z, 1 + (int)(RND % 6)) g[RND % n] = (char)RND;
      if (k % 3 == 0) m = RND % n;
      file_write(p, g, m), free(g);
      if (i < 5 || i == 7) {
        if ((q = scene_open(p, err, sizeof err))) scene_update(q), scene_free(q);
      }
      else {
        q = scene_new(0);
        img_load(q, p, err, sizeof err);
        scene_free(q);
      }
      g_n++;
    }
    free(f);
    remove(p);
  }
  scene_free(s);
}

static void t_cloth(void) {                                 /* a curtain: held above, free below */
  Scene *s = scene_new(0);
  int id = add_mesh_obj(s, "curtain", prim_grid(8, 24, 1, 1))->id, n = -1, m = 0;
  Obj *o = obj_get(s, id);
  FCurve f = { .own = O_OBJ, .id = id, .idx = 0 };
  V3 at[2][3], *rest, *mid;
  double top = 0, lag = 0, back = 0, same = 0, dn = 0, tilt = 0;
  PMesh *p = data_get(s, o->data)->m;
  FOR(i, p->nv) p->v[i] = v3(p->v[i].x, .002 * p->v[i].x, p->v[i].y), n = p->v[i].z < (n < 0 ? 9 : p->v[n].z) ? i : n, m = p->v[i].z > p->v[m].z ? i : m;
  p->gen = stamp(), rest = xalloc(sizeof(V3) * (size_t)p->nv), mid = xalloc(sizeof(V3) * (size_t)p->nv), memcpy(rest, p->v, sizeof(V3) * (size_t)p->nv);
  mod_add(o, type_find(mod_def, n_mod_def, "CLOTH"), 0);
  strcpy(f.path, "location"), fc_key(&f, 10, 0, 1), fc_key(&f, 20, 2, 1);
  PUSH(s->fc, s->nfc, f);
  s->set.start = 1, s->set.end = 120, s->gen = stamp();
#define AT(t) (scene_frame(s, t), scene_update(s), o = obj_get(s, id))
  AT(5);
  FOR(i, o->ev->nv) same = fmax(same, vdist(o->ev->v[i], rest[i]));
  OK(same < 1e-6, "at rest it moves by %g", same);
  AT(15), lag = o->ev->v[n].x - rest[n].x, top = vdist(o->ev->v[m], rest[m]), memcpy(mid, o->ev->v, sizeof(V3) * (size_t)o->ev->nv);
  OK(lag < -.02 && top < 1e-4, "on the way its hem is %g behind, its top %g off", lag, top);
  for (int t = 20; t < 40; t++) AT(t), back = fmax(back, o->ev->v[n].x - rest[n].x);
  OK(back > .01, "it swings %g past", back);
  AT(120);
  FOR(i, o->ev->nv) dn = fmax(dn, vdist(o->ev->v[i], rest[i]));
  OK(dn < .01, "it does not come to rest: %g", dn);
  AT(15), same = 0;
  FOR(i, o->ev->nv) same = fmax(same, vdist(o->ev->v[i], mid[i]));
  OK(same == 0, "the same frame differs by %g", same);
  s->fc[0].k[0].v = 1e-9, s->gen = stamp(), AT(3), AT(9), AT(12), s->fc[0].k[0].v = 0, s->gen = stamp(), same = 0;
  FOR(i, COUNT(g_cl)) free(g_cl[i].x), free(g_cl[i].st), g_cl[i] = (Cloth) { 0 };
  AT(15);                                                    /* at once, not step by step */
  FOR(i, o->ev->nv) same = fmax(same, vdist(o->ev->v[i], mid[i]));
  OK(same == 0, "in one go it differs by %g", same);
  free(s->fc[0].k), s->nfc = 0, o->rot[1] = .5, euler_quat(o->rot, o->rotmode, o->quat), s->gen = stamp(), AT(5);
  tilt = mat_pt(&o->world, o->ev->v[n]).x - mat_pt(&o->world, rest[n]).x;      /* leaning, the hem hangs back towards below the top */
  OK(tilt > .01, "leaning, it does not hang: %g", tilt);
  o->scale[0] = o->scale[1] = o->scale[2] = 0, s->gen = stamp(), AT(6);
  same = 0;
  FOR(i, o->ev->nv) same += !isfinite(o->ev->v[i].x + o->ev->v[i].y + o->ev->v[i].z);
  OK(same == 0, "scaled to nothing: %g broken", same);
#undef AT
  free(rest), free(mid);
  scene_free(s);
}
static void t_human(int part) {                              /* 0: all; 1 to 8: one part, to run side by side */
  static const char *const w[5][5] = { { "short", "bob", "long", "twin", "pony" }, { "tee", "dress", "hoodie" }, { "stand", "wave", "banzai", "walk", "sit" }, { "smile", "open", "wink", "calm" }, { "none", "walk", "wave", "bounce" } };
  FOR(k, 15) {
    Scene *s = scene_new(0);
    char a[300];
    V3 lo = v3(1e9, 1e9, 1e9), hi = vmul(lo, -1);
    snprintf(a, sizeof a, "{\"type\":\"human\",\"height\":%g,\"hair\":\"%s\",\"outfit\":\"%s\",\"pose\":\"%s\",\"face\":\"%s\",\"motion\":\"%s\"}", 1 + k * .1, w[0][k % 5], w[1][k % 3], w[2][(k / 3) % 5], w[3][k % 4], w[4][(k + 1) % 4]);
    DO(s, "add", a);
    FOR(f, 3) {
      scene_frame(s, 1 + f * 7), scene_update(s);
      FOR(i, s->no) if (s->o[i].ev) FOR(z, s->o[i].ev->nv) {
          V3 p = mat_pt(&s->o[i].world, s->o[i].ev->v[z]);
          if (!isfinite(p.x + p.y + p.z)) {
            OK(0, "%s: not a number in %s", a, s->o[i].name);
            break;
          }
          if (!f) lo = v3(fmin(lo.x, p.x), fmin(lo.y, p.y), fmin(lo.z, p.z)), hi = v3(fmax(hi.x, p.x), fmax(hi.y, p.y), fmax(hi.z, p.z));
        }
    }
    OK(s->no > 8, "%s: %d parts", a, s->no);
    if (w[2][(k / 3) % 5][0] == 's' && w[2][(k / 3) % 5][1] == 't' && !strcmp(w[4][(k + 1) % 4], "none")) OK(near_(hi.z - lo.z, 1 + k * .1, .12), "%s is %g high", a, hi.z - lo.z);
    scene_free(s);
  }
  FOR(k, 8) if (!part || k % 8 == part - 1) {                /* Mai, in all her poses and faces */
    static const char *const p[] = { "chest", "stand", "wave", "banzai", "walk", "sit", "hands", "chest" }, *const f[] = { "open", "smile", "wink", "calm", "happy", "shy", "surprise", "puru" }, *const m[] = { "none", "walk", "wave", "bounce", "puru" }, *const h[] = { "relaxed", "fist", "hold", "flat", "open" };
    Scene *s = scene_new(0);
    char a[300];
    double lo = 1e9, hi = -1e9;
    int bad = 0;
    snprintf(a, sizeof a, "{\"type\":\"human\",\"character\":\"mai\",\"pose\":\"%s\",\"face\":\"%s\",\"motion\":\"%s\",\"hand_r\":\"%s\",\"hand_l\":\"%s\",\"outfit\":\"%s\"}", p[k], f[k], m[k % 5], h[k % 5], h[(k + 2) % 5], k & 1 ? "sailor" : "casual");
    DO(s, "add", a);
    FOR(z, 2) {
      scene_frame(s, 1 + z * 7), scene_update(s);
      FOR(i, s->no) if (s->o[i].ev) FOR(v, s->o[i].ev->nv) {
          V3 q = mat_pt(&s->o[i].world, s->o[i].ev->v[v]);
          bad += !isfinite(q.x + q.y + q.z);
          if (!z) lo = fmin(lo, q.z), hi = fmax(hi, q.z);
        }
    }
    OK(!bad && s->no >= 14, "%s: %d parts, %d broken", a, s->no, bad);
    if (k < 2) OK(near_(hi - lo, 1.58, .02), "%s is %g high", a, hi - lo);
    scene_free(s);
  }
}

static double mean(Scene *s, int samples) {                  /* of a picture through the camera */
  View v;
  Render *r;
  double a = 0;
  scene_update(s);
  view_camera(s, obj_get(s, s->camera), 32, 32, &v);
  r = render_new(s, &v, 32, 32, ST_RENDER, samples, 0);
  while (!render_step(r, .5));
  FOR(i, 32 * 32) FOR(k, 3) a += r->acc[i * 4 + k] / r->samples / (32 * 32 * 3);
  render_free(r);
  return a;
}
const char *__lsan_default_suppressions(void), *__lsan_default_options(void);
const char *__lsan_default_options(void) { return "print_suppressions=0"; }
const char *__lsan_default_suppressions(void) { return "leak:libgallium\nleak:libEGL\nleak:libLLVM\n"; }      /* what the driver keeps */
static void t_gpu(void) {                                   /* the same picture with and without the card, in one go and in small steps */
  Scene *s = scene_new(1);
  Render *r[3];
  View v;
  int w = 320, h = 200, used = 0;
  DO(s, "add", "{\"type\":\"human\",\"location\":[1.5,0,0]}");
  scene_update(s), view_camera(s, obj_get(s, s->camera), w, h, &v);
  FOR(k, 3) {
    double sum = 0;
    int n = 0;
    render_device(k ? "auto" : "cpu");
    r[k] = render_new(s, &v, w, h, ST_RENDER, 8, 0);
    while (!render_step(r[k], k == 2 ? .06 : 0) && n < 100000) n++;
    if (k) used |= g_ngpu > 0;
    FOR(i, r[k]->tx * r[k]->ty) sum += r[k]->cnt[i];
    OK(sum == (double)w * h * 8, "%d: %g paths", k, sum);
    if (k) {
      double d = 0, a = 0;
      FOR(i, w * h * 4) d += fabs(r[k]->acc[i] - r[0]->acc[i]), a += fabs(r[0]->acc[i]);
      OK(d < a * .003, "%d: differs by %g of %g", k, d, a);
    }
  }
  FOR(k, 3) render_free(r[k]);
  printf("gpu: %s\n", used ? g_gpu[0].name : "no card, only the processor was tested");
  scene_free(s);
}
static void t_film(void) {                                  /* pictures that use the light of those before are as good as pictures alone */
  Scene *s = scene_new(1);
  Past *past = NULL;
  Render *r;
  unsigned char *ref = NULL, *p[2] = {0};
  int w = 240, h = 160, lit = 0;
  double e[2] = {0};
  View v;
  DO(s, "add", "{\"type\":\"plane\",\"size\":20,\"location\":[0,0,-1]}");
  DO(s, "add", "{\"type\":\"human\",\"location\":[1.8,0,-1]}");
  FOR(k, 9) {                                                /* six of the film, then one alone, then what is right */
    int film = k < 7, f = MIN(k, 6);
    Obj *c;
    if (k == 8) s->set.denoise = 0;
    c = obj_get(s, s->camera), c->loc[0] += film ? .03 : 0;
    FOR(i, s->no) if (!strcmp(s->o[i].name, "Cube")) s->o[i].loc[1] += film ? .02 : 0;
    scene_update(s), view_camera(s, obj_get(s, s->camera), w, h, &v);
    r = render_new(s, &v, w, h, ST_RENDER, k == 8 ? 400 : 12, 0);
    if (film) render_follow(r, &past, f);
    if (k == 6) lit = r->lit;
    while (!render_step(r, 0)) {}
    if (k >= 6) {
      unsigned char *q = render_rgba(r, 1);
      if (k == 8) ref = q;
      else p[k - 6] = q;
    }
    else free(render_rgba(r, 1));
    render_free(r);
  }
  render_forget(&past);
  FOR(k, 2) FOR(i, w * h * 4) e[k] += abs(p[k][i] - ref[i]) / (double)(w * h * 4);
  OK(lit == 4 && !past, "%d paths look for light", lit);
  OK(e[0] < e[1] * 1.15 && e[0] < 4, "the film is off by %.3f, a picture alone by %.3f", e[0], e[1]);
  printf("film: off by %.3f, alone %.3f\n", e[0], e[1]);
  FOR(k, 2) free(p[k]);
  free(ref), scene_free(s);
}
static void t_light(void) {
  static const char *const lamp[] = { "{\"type\":\"light\",\"kind\":\"SUN\",\"energy\":3.14159265}", "{\"type\":\"light\",\"energy\":1000,\"location\":[0,0,10]}" };
  const double want[] = { 1, 1000 / (4 * M_PI) / 100 / M_PI };
  FOR(k, 2) {                                                /* a white sheet of paper under a lamp */
    Scene *s = scene_new(0);
    Mtl *m;
    double a;
    FOR(i, 3) s->world.n[0].in[0].v[i] = 0;
    DO(s, "add", "{\"type\":\"plane\",\"size\":2}");
    m = mat_add(s, "white");
    FOR(i, 3) m->n[mat_shader(m)].in[KS_BASE].v[i] = 1;
    m->n[mat_shader(m)].in[KS_SPEC].v[0] = 0;
    {
      Data *d = data_get(s, obj_get(s, s->active)->data);
      int id = m->id;
      PUSH(d->mat, d->nmat, id);
    }
    DO(s, "add", lamp[k]);
    DO(s, "add", "{\"type\":\"camera\",\"location\":[0,0,1]}");
    a = mean(s, 32);
    OK(near_(a / want[k], 1, .03), "lamp %d: %g, not %g", k, a, want[k]);
    scene_free(s);
  }
  FOR(k, 3) {                                                /* white in white light is not to be seen */
    Scene *s = scene_new(0);
    Mtl *m;
    double a;
    FOR(i, 3) s->world.n[0].in[0].v[i] = 1;
    DO(s, "add", "{\"type\":\"uv_sphere\"}");
    m = mat_add(s, "white");
    {
      Node *p = &m->n[mat_shader(m)];
      FOR(i, 3) p->in[KS_BASE].v[i] = 1;
      if (k == 1) p->in[KS_METAL].v[0] = 1, p->in[KS_ROUGH].v[0] = .2f;
      if (k == 2) p->in[KS_TRANS].v[0] = 1, p->in[KS_ROUGH].v[0] = 0;
    }
    {
      Data *d = data_get(s, obj_get(s, s->active)->data);
      int id = m->id;
      PUSH(d->mat, d->nmat, id);
    }
    DO(s, "add", "{\"type\":\"camera\",\"location\":[0,0,5]}");
    a = mean(s, 32);
    OK(a > .9 && a < 1.04, "furnace %d: %g", k, a);
    scene_free(s);
  }
}

/* the Python side, through the program itself */
static const char py_text[] =
  "import bpy, bmesh, math\nfrom mathutils import Vector, Euler\n"
  "def near(a, b, t=1e-6): assert abs(a - b) <= t * max(1, abs(b)), (a, b)\n"
  "for o in ('XYZ', 'XZY', 'YXZ', 'YZX', 'ZXY', 'ZYX'):\n    e = Euler((.3, .4, .5), o); f = e.to_matrix().to_euler(o)\n    for a, b in zip(e, f): near(a, b)\n"
  "bpy.ops.object.select_all(action='SELECT'); bpy.ops.object.delete()\nassert not bpy.data.objects\n"
  "bpy.ops.mesh.primitive_cube_add(size=2, location=(0, 0, 1)); c = bpy.context.object; c.name = '箱'\n"
  "m = c.modifiers.new('Bevel', 'BEVEL'); m.width = .1; m.segments = 3\n"
  "mat = bpy.data.materials.new('赤'); mat.use_nodes = True; b = mat.node_tree.nodes['Principled BSDF']\n"
  "b.inputs['Base Color'].default_value = (.8, .05, .03, 1); c.data.materials.append(mat)\n"
  "n = mat.node_tree.nodes.new('ShaderNodeTexNoise'); mat.node_tree.links.new(n.outputs['Color'], b.inputs['Base Color'])\nassert b.inputs['Base Color'].is_linked\n"
  "me = bpy.data.meshes.new('m'); bm = bmesh.new(); bmesh.ops.create_cube(bm, size=1); near(bm.calc_volume(), 1)\n"
  "bmesh.ops.bevel(bm, geom=bm.edges[:], offset=.05, segments=2, affect='EDGES'); assert all(e.is_manifold for e in bm.edges); near(bm.calc_volume(), .987, .01)\n"
  "bm.to_mesh(me); bm.free(); o = bpy.data.objects.new('柱', me); bpy.context.collection.objects.link(o)\n"
  "for f, z in ((1, 1), (41, 3)):\n    c.location.z = z; c.keyframe_insert('location', frame=f)\n"
  "bpy.context.scene.frame_set(21); near(c.location.z, 2); bpy.context.scene.frame_set(1)\n"
  "bpy.ops.object.text_add(); t = bpy.context.object; t.data.body = 'あA'; t.data.extrude = .1; bpy.context.view_layer.update()\nassert t.dimensions.x > .5 and t.dimensions.z > .1, t.dimensions\n"
  "m = c.modifiers.new('Cloth', 'CLOTH'); m.settings.mass = .3; m.wind = (1, 0, 0); near(m.wind[0], 1); m.settings.air_damping = 2; near(m.air_damping, 2); c.modifiers.remove(m)\n"
  "bpy.ops.mesh.primitive_human_add(hair='twin', motion='walk'); assert len(bpy.data.objects) > 10\n"
  "bpy.ops.object.camera_add(location=(6, -6, 4)); bpy.context.scene.camera = bpy.context.object\n"
  "r = bpy.context.scene.render; r.resolution_x = 64; r.resolution_y = 36; bpy.context.scene.cycles.samples = 2; r.filepath = D + '/py.png'; bpy.ops.render.render(write_still=True)\n"
  "try: bpy.ops.mesh.nonsense()\nexcept AttributeError: pass\nelse: assert 0\n"
  "bpy.ops.wm.save_as_mainfile(filepath=D + '/py.b3d'); print('all well')\n";
static void t_py(const char *prog) {
  char p[600], c[2000], line[400] = "";
  Buf b = {0};
  Scene *s;
  FILE *f;
  int well = 0;
  snprintf(p, sizeof p, "%s/t.py", g_dir);
  buf_fmt(&b, "D = '%s'\n%s", g_dir, py_text);
  OK(file_write(p, b.p, b.n), "%s", p);
  free(b.p);
  snprintf(c, sizeof c, "%s --python %s 2>&1", prog, p);
  f = popen(c, "r");
  while (f && fgets(line, sizeof line, f)) {
    if (strstr(line, "all well")) well = 1;
    else printf("  %s", line);
  }
  OK(f && !pclose(f) && well, "the script stopped");
  snprintf(p, sizeof p, "%s/py.b3d", g_dir);
  s = scene_open(p, line, sizeof line);
  OK(s && obj_named(s, "箱") && obj_named(s, "Human"), "what the script saved: %s", s ? "objects are missing" : line);
  if (s) scene_free(s);
}
int main(int argc, char **argv) {
  const char *g = argc > 1 ? argv[1] : "mesh";
  double t = clock_s();
  if (argc > 2) g_dir = argv[2];
  if (!strcmp(g, "mesh")) t_mesh();
  else if (!strcmp(g, "mods")) t_mods(), t_cloth();
  else if (!strcmp(g, "files")) t_files();
  else if (!strcmp(g, "small")) t_small();
  else if (!strcmp(g, "broken")) t_broken(argc > 3 ? (unsigned)atoi(argv[3]) : 1);
  else if (!strcmp(g, "human")) t_human(argc > 3 ? atoi(argv[3]) : 0);
  else if (!strcmp(g, "light")) t_light();
  else if (!strcmp(g, "gpu")) t_gpu();
  else if (!strcmp(g, "film")) t_film();
  else if (!strcmp(g, "py") && argc > 3) t_py(argv[3]);
  else return printf("no group %s\n", g), 2;
  printf("%-7s %4d checks, %d failed, %.1f s\n", g, g_n, g_bad, clock_s() - t);
  return g_bad > 0;
}
