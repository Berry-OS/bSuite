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
  static const char *const ext[] = { "b3d", "glb", "gltf", "obj", "stl", "ply", "off", "3mf", "fbx", "dae", "blend" };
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

/* what the formats of Blender and others keep: names, parents, materials, sharp edges, both modifiers */
static void t_kept(void) {
  static const char *const ext[] = { "blend", "fbx", "dae" }, *const tx[] = { "glb", "gltf", "obj", "3mf", "blend", "fbx", "dae" };
  char p[600], err[300] = "";
  Scene *s = scene_new(0), *q;
  const float red[4] = { .8f, .1f, .05f, 1 };
  Obj *a, *b;
  Mtl *m = mat_add(s, "赤");
  int id;
  cats_scene c;
  mat_simple(m, red, .25, .3), id = m->id;
  a = add_mesh_obj(s, "土台", prim_sphere(12, 8, 1)), SET3(a->loc, v3(1, 2, 3)), a->scale[1] = 2;
  { Data *d = data_get(s, a->data); PUSH(d->mat, d->nmat, id); }
  id = a->id;
  b = add_mesh_obj(s, "子", prim_grid(3, 3, 1, 1)), b->parent = id, SET3(b->loc, v3(0, 0, 2));
  FOR(i, (int)COUNT(ext)) {
    const Obj *x, *y;
    snprintf(p, sizeof p, "%s/k.%s", g_dir, ext[i]);
    OK(scene_export(s, p, 0, err, sizeof err), "%s: %s", ext[i], err);
    q = scene_open(p, err, sizeof err);
    OK(q != NULL, "%s: %s", ext[i], err);
    if (!q) continue;
    scene_update(q);
    x = obj_named(q, "土台"), y = obj_named(q, "子");
    OK(x && y && y->parent == x->id, "%s: names or parents are lost", ext[i]);
    if (x && y) {
      const Data *d = data_get(q, x->data);
      const Mtl *t = d->nmat ? mat_get(q, d->mat[0]) : NULL;
      OK(vdist(mat_pt(&y->world, v3(0, 0, 0)), v3(1, 2, 5)) < 1e-4, "%s: the child is elsewhere", ext[i]);
      OK(t && !strcmp(t->name, "赤") && fabsf(t->n[mat_shader(t)].in[KS_BASE].v[0] - .8f) < .01f, "%s: the material is lost", ext[i]);
      OK(d->m->nf == data_get(s, s->o[0].data)->m->nf, "%s: %d faces", ext[i], d->m->nf);
    }
    scene_free(q);
  }
  {                                                          /* a picture as the colour */
    unsigned char px[4 * 4 * 4];
    int im;
    FOR(k, (int)sizeof px) px[k] = (unsigned char)(k * 7 | (k % 4 == 3 ? 255 : 0));
    snprintf(p, sizeof p, "%s/kt.png", g_dir), png_save(p, px, 4, 4);
    im = img_load(s, p, err, sizeof err);
    mat_texture(&s->m[s->nm - 1], N_IMAGE, 1, im);
    { PMesh *z = data_get(s, s->o[0].data)->m; pm_uv_on(z); FOR(k, z->nc) z->uv[k] = v2(k % 4 / 4., k % 3 / 3.); z->gen = stamp(); }
    FOR(i, (int)COUNT(tx)) {
      const Img *t = NULL;
      snprintf(p, sizeof p, "%s/kt.%s", g_dir, tx[i]);
      OK(im && scene_export(s, p, 0, err, sizeof err), "%s with a picture: %s", tx[i], err);
      if (!(q = scene_open(p, err, sizeof err))) continue;
      FOR(k, q->nm) if (base_img(q, &q->m[k])) t = base_img(q, &q->m[k]);
      OK(t && t->nfile == s->im[0]->nfile, "%s: the picture is lost", tx[i]);
      scene_free(q);
    }
  }
  scene_free(s);
  cats_scene_init(&c), c.up = CATS_UP_Z, c.unit = 1;        /* half a box that a file leaves to its modifiers */
  {
    static const uint32_t f[5][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 1, 3, 7, 5 } };
    int32_t k = cats_scene_mesh(&c, "half");
    FOR(i, 8) cats_mesh_vertex(&c, k, i & 1, i & 2 ? 1 : 0, i & 4 ? 1 : 0);
    FOR(i, 5) cats_mesh_face(&c, k, 4, f[i], -1, 0);
    k = cats_scene_node(&c, "half", -1, k), c.node[k].mirror = 1, c.node[k].mirror_merge = .01;
  }
  snprintf(p, sizeof p, "%s/half.blend", g_dir);
  OK(mesh_save(p, &c, err, sizeof err), "%s", err);
  cats_scene_free(&c);
  q = scene_open(p, err, sizeof err);
  OK(q != NULL, "%s", err);
  if (!q) return;
  scene_update(q);
  OK(q->no == 1 && q->o[0].nmod == 1 && near_(volume(q->o[0].ev), 2, 1e-6), "the mirror gives %g", volume(q->o[0].ev));
  scene_free(q);
}

/* the poses of a film: what they have in common is there once, in the file and in memory; nothing else changes */
static void t_poses(void) {
  enum { N = 6 };
  char p[600], err[300] = "", *w;
  Scene *s = scene_new(0), *q[2];
  Buf t = {0};
  J *j;
  size_t one = 0, all = 0;
  int id[N];
  FOR(i, N) {
    PMesh *m = prim_sphere(96, 64, 1.7);
    pm_link(m, NULL, NULL), pm_uv_on(m);
    FOR(k, m->nc) m->uv[k] = v2(sin(k), 1. / (k + 1));
    FOR(k, m->nv) m->v[k].x += i == 3 ? 0 : sin(k * 12.9 + i * .05) * .3, m->v[k].z += i == 4 ? 1 : 0;      /* 4: another grid */
    if (i == 2) m->vf[7] |= SEL;                             /* 2: not the same as the others */
    if (i == 5) memcpy(m->v, data_get(s, id[4])->m->v, sizeof(V3) * (size_t)m->nv);      /* 5: stands still */
    id[i] = add_mesh_obj(s, "pose", m)->data;
    snprintf(p, sizeof p, "%s/poses.b3d", g_dir);
    OK(scene_save(s, p, err, sizeof err), "%s", err);
    free(file_read(p, &all));
    if (!i) one = all;
  }
  OK(all < one * 5, "%zu bytes for one, %zu for %d", one, all, N);
  FOR(k, 2) {
    q[k] = scene_open(p, err, sizeof err);
    OK(q[k] && !*err, "%s", err);
    if (!q[k]) return;
    FOR(i, N) {
      const PMesh *a = data_get(k ? q[0] : s, id[i])->m, *b = data_get(q[k], id[i])->m;
      double d = 0;
      OK(pm_same(a, b) && !b->from == (i == 0 || i == 2), "file %d, pose %d: other numbers, or not shared", k, i);
      FOR(z, a->nv) d = fmax(d, vdist(a->v[z], b->v[z]));
      OK(k ? d == 0 : d < 5e-7, "file %d, pose %d: off by %g", k, i, d);
    }
    if (!k) OK(scene_save(q[0], p, err, sizeof err), "%s", err);
  }
  {                                                          /* a change stays with the one that was changed */
    Data *a = data_get(q[1], id[1]), *b = data_get(q[1], id[3]);
    PMesh *m = data_own(a);
    OK(!m->from && b->m->from && m->uv != b->m->uv, "still shared");
    m->uv[0].x = 9, m->c[0] = 0;
    OK(b->m->uv[0].x != 9 && data_get(q[0], id[0])->m->uv[0].x != 9, "others changed, too");
  }
  scene_free(q[0]);
  data_free(&q[1]->d[0]), memmove(q[1]->d, q[1]->d + 1, sizeof(Data) * (size_t)--q[1]->nd);      /* the owner goes first */
  OK(data_get(q[1], id[4])->m->uv[5].x == sin(5), "the arrays went with their owner");
  scene_free(q[1]);
  scene_text(&t, s, 2);                                      /* whoever is meant is not there: said, not hidden */
  w = strstr(t.p, "\"like\":");
  OK(w != NULL, "no pose is like another");
  if (w) {
    w[7] = '9';
    j = j_parse(t.p, t.n, err, sizeof err);
    q[0] = scene_new(0), *err = 0;
    if (j) scene_apply(q[0], j, err, sizeof err);
    OK(j && *err, "a missing pose was not noticed");
    scene_free(q[0]), j_free(j);
  }
  free(t.p);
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
/* a figure of two triangles: one hangs on the hips and can stretch, one is the left arm */
static void vrm_make(const char *p, int old, int sway) {      /* sway: the lower points hang from a spring bone */
  const float m = old ? -1 : 1, d[] = { -.1f * m, 0, 0, .1f * m, 0, 0, 0, 1.5f, 0, .2f * m, 1.4f, 0, .7f * m, 1.4f, 0, .7f * m, 1.5f, 0,
    0, 0, 0, 0, 0, 0, 0, .5f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0,
    1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -.2f * m, -1.4f, 0, 1 };
  unsigned char j[24] = {0};
  Buf b = {0}, all = {0};
  FOR(i, sway ? 2 : 3) j[(sway ? 0 : 12) + i * 4] = 1;
  buf_add(&all, d, sizeof d), buf_add(&all, j, sizeof j);
  buf_fmt(&b, "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":%zu,\"uri\":\"data:application/octet-stream;base64,", all.n);
  b64_put(&b, all.p, all.n);
  buf_str(&b, "\"}],\"bufferViews\":[{\"buffer\":0,\"byteLength\":72},{\"buffer\":0,\"byteOffset\":72,\"byteLength\":72},{\"buffer\":0,\"byteOffset\":144,\"byteLength\":96},{\"buffer\":0,\"byteOffset\":240,\"byteLength\":128},{\"buffer\":0,\"byteOffset\":368,\"byteLength\":24}],"
    "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":6,\"type\":\"VEC3\"},{\"bufferView\":1,\"componentType\":5126,\"count\":6,\"type\":\"VEC3\"},{\"bufferView\":2,\"componentType\":5126,\"count\":6,\"type\":\"VEC4\"},{\"bufferView\":3,\"componentType\":5126,\"count\":2,\"type\":\"MAT4\"},{\"bufferView\":4,\"componentType\":5121,\"count\":6,\"type\":\"VEC4\"}],"
    "\"materials\":[{\"name\":\"N00_000_00_Face_00_SKIN (Instance)\",\"alphaMode\":\"MASK\",\"extensions\":{\"VRMC_materials_mtoon\":{\"outlineWidthMode\":\"worldCoordinates\",\"outlineWidthFactor\":0.001,\"outlineColorFactor\":[0.1,0,0]}}}],"
    "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"JOINTS_0\":4,\"WEIGHTS_0\":2},\"material\":0,\"targets\":[{\"POSITION\":1}]}],\"extras\":{\"targetNames\":[\"Up\"]}}],\"skins\":[{\"joints\":[0,1],\"inverseBindMatrices\":3}],");
  buf_fmt(&b, "\"nodes\":[{\"name\":\"Hips\",\"translation\":[0,1,0],\"children\":[1]},{\"name\":\"Arm\",\"translation\":[%g,0.4,0]},{\"name\":\"Face\",\"mesh\":0,\"skin\":0}],\"extensions\":", .2 * m);
  if (sway) buf_str(&b, old ? "{\"VRM\":{\"secondaryAnimation\":{\"boneGroups\":[{\"bones\":[1]}]}," : "{\"VRMC_springBone\":{\"springs\":[{\"joints\":[{\"node\":1}]}]},");
  buf_str(&b, (old ? "{\"VRM\":{\"meta\":{\"title\":\"Doll\"},\"humanoid\":{\"humanBones\":[{\"bone\":\"hips\",\"node\":0},{\"bone\":\"leftUpperArm\",\"node\":1}]},\"blendShapeMaster\":{\"blendShapeGroups\":[{\"name\":\"Joy\",\"presetName\":\"joy\",\"binds\":[{\"mesh\":0,\"index\":0,\"weight\":100}]}]}}}}"
    : "{\"VRMC_vrm\":{\"meta\":{\"name\":\"Doll\"},\"humanoid\":{\"humanBones\":{\"hips\":{\"node\":0},\"leftUpperArm\":{\"node\":1}}},\"expressions\":{\"preset\":{\"happy\":{\"morphTargetBinds\":[{\"node\":2,\"index\":0,\"weight\":1}]}}}}}}") + (sway ? old ? 8 : 1 : 0));
  OK(file_write(p, b.p, b.n), "%s", p);
  free(b.p), free(all.p);
}
/* rows that are not written are 0, or what the view says */
static void t_sparse(void) {
  static const char *const pos[] = { "", "\"bufferView\":2," }, *const at[] = { "[0,2]", "[0,9]" };
  const float base[9] = { 5, 5, 5, 1, 0, 0, 7, 7, 7 }, v[6] = { 0, 0, 0, 0, 0, 3 };
  FOR(k, 3) {                                                /* alone, over a view, with a row that is not there */
    Buf b = {0}, raw = {0};
    unsigned char ix[4] = { 0, k == 2 ? 9 : 2 };
    char p[600], err[300] = "";
    Scene *s;
    buf_add(&raw, ix, 4), buf_add(&raw, v, sizeof v), buf_add(&raw, base, sizeof base);
    buf_fmt(&b, "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":%zu,\"uri\":\"data:application/octet-stream;base64,", raw.n);
    b64_put(&b, raw.p, raw.n);
    buf_fmt(&b, "\"}],\"bufferViews\":[{\"buffer\":0,\"byteLength\":4},{\"buffer\":0,\"byteOffset\":4,\"byteLength\":24},{\"buffer\":0,\"byteOffset\":28,\"byteLength\":36}],"
      "\"accessors\":[{%s\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"sparse\":{\"count\":2,\"indices\":{\"bufferView\":0,\"componentType\":5121},\"values\":{\"bufferView\":1}}}],"
      "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0}", pos[k > 0]);
    snprintf(p, sizeof p, "%s/sparse%d.gltf", g_dir, k);
    OK(file_write(p, b.p, b.n), "%s", p);
    s = scene_open(p, err, sizeof err);
    OK(s && s->nd > 0, "sparse %d %s: %s", k, at[k == 2], err);
    if (s) {
      double z = -9, x = -9, y = 9;                          /* the scene stands on its other axis: y is up in the file */
      scene_update(s);
      FOR(i, s->no) if (s->o[i].ev) FOR(q, s->o[i].ev->nv) {
          V3 w = mat_pt(&s->o[i].world, s->o[i].ev->v[q]);
          x = fmax(x, w.x), z = fmax(z, w.z), y = fmin(y, w.y);
        }
      if (!k) OK(near_(x, 0, 1e-6) && near_(z, 0, 1e-6) && near_(y, -3, 1e-6), "sparse alone: %g %g %g", x, y, z);
      else if (k == 1) OK(near_(x, 1, 1e-6) && near_(z, 0, 1e-6) && near_(y, -3, 1e-6), "sparse over a view: %g %g %g", x, y, z);
      scene_free(s);
    }
    free(b.p), free(raw.p);
  }
}
/* a picture that is there twice is kept once in the file and twice in the scene */
static void t_same(void) {
  unsigned char px[32 * 32 * 4];
  char p[600], err[300] = "";
  Scene *s = scene_new(0), *q;
  Buf b = {0};
  int n = 0;
  FOR(i, (int)sizeof px) px[i] = (unsigned char)(i * 7919 >> 5);
  snprintf(p, sizeof p, "%s/same.png", g_dir), png_save(p, px, 32, 32);
  FOR(i, 3) OK(img_load(s, p, err, sizeof err), "%s", err);
  px[5] ^= 255, snprintf(p, sizeof p, "%s/other.png", g_dir), png_save(p, px, 32, 32);
  OK(img_load(s, p, err, sizeof err), "%s", err);
  snprintf(s->im[1]->name, sizeof s->im[1]->name, "二枚目");
  scene_text(&b, s, 1);
  for (const char *c = b.p; (c = strstr(c, "\"file\":")); c++) n++;
  OK(n == 2, "%d pictures are written", n);
  snprintf(p, sizeof p, "%s/same.b3d", g_dir);
  OK(scene_save(s, p, err, sizeof err), "%s", err);
  q = scene_open(p, err, sizeof err);
  OK(q && q->nim == s->nim, "same.b3d: %d pictures, %s", q ? q->nim : -1, err);
  if (q && q->nim == s->nim) FOR(i, s->nim) OK(q->im[i]->id == s->im[i]->id && !strcmp(q->im[i]->name, s->im[i]->name) && q->im[i]->nfile == s->im[i]->nfile && !memcmp(q->im[i]->file, s->im[i]->file, s->im[i]->nfile) && q->im[i]->px, "picture %d is another one", i);
  free(b.p), scene_free(s);
  if (q) scene_free(q);
}
static void t_vrm(void) {
  static const struct { const char *opt; double x, z, top; } w[] = {          /* the end of the arm, and the highest point */
    { "\"pose\":\"t\"", .7, 1.4, 1.5 }, { "\"pose\":{\"base\":\"t\",\"leftUpperArm\":[0,0,-90]}", .2, .9, 1.5 }, { "\"pose\":\"t\",\"height\":3", 1.4, 2.8, 3 },
    { "\"pose\":\"t\",\"face\":\"happy\"", .7, 1.4, 2 }, { "\"pose\":\"t\",\"face\":{\"joy\":0.5}", .7, 1.4, 1.75 }, { "\"pose\":\"t\",\"face\":{\"Up\":0.2}", .7, 1.4, 1.6 } };
  char p[600], c[900], err[300];
  FOR(old, 2) FOR(i, (int)COUNT(w)) FOR(line, 2) {
        Scene *s = scene_new(0);
        const Obj *o;
        double best = 9, top = -9;
        snprintf(p, sizeof p, "%s/doll%d.vrm", g_dir, old);
        if (!i && !line) vrm_make(p, old, 0);
        snprintf(c, sizeof c, "{\"path\":\"%s\",\"outline\":%d,%s}", p, line, w[i].opt);
        DO(s, "import", c);
        o = obj_named(s, "Face");
        OK(o && o->ev && obj_named(s, "Doll"), "%s: no figure", c);
        if (o && o->ev) {
          OK(o->ev->nf == 2 + 2 * line && data_get(s, o->data)->nmat == 1 + line, "%s: %d faces", c, o->ev->nf);
          FOR(k, o->ev->nv) {
            V3 v = mat_pt(&o->world, o->ev->v[k]);
            best = fmin(best, vdist(v, v3(w[i].x, 0, w[i].z))), top = fmax(top, v.z);
          }
          OK(best < 1e-6 && near_(top, w[i].top, 2e-3), "%s: old %d: the arm is %g away, the top at %g", c, old, best, top);
        }
        scene_free(s);
      }
  FOR(old, 2) FOR(on, 2) {                                   /* what hangs from spring bones sways, held where they do not reach */
      Scene *s = scene_new(0);
      const Obj *o;
      snprintf(p, sizeof p, "%s/sway%d.vrm", g_dir, old);
      if (!on) vrm_make(p, old, 1);
      snprintf(c, sizeof c, on ? "{\"path\":\"%s\",\"pose\":\"t\"}" : "{\"path\":\"%s\",\"pose\":\"t\",\"sway\":0}", p);
      DO(s, "import", c);
      s->set.frame = 20, scene_update(s);
      o = obj_named(s, "Face");
      OK(o && o->nmod == on, "%s: old %d: %d modifiers", c, old, o ? o->nmod : -1);
      if (o && o->nmod == 1 && o->ev) {
        const double *v = o->mod[0].v;
        double low = 0, high = 0;
        const PMesh *m = data_get(s, o->data)->m;
        FOR(k, m->nv) {
          double d = vdist(m->v[k], o->ev->v[k]);
          if (m->v[k].z < .1) low = fmax(low, d);
          else high = fmax(high, d);
        }
        OK(!v[10] && !v[11] && v[8] > .5 && v[4] > 0 && low > 1e-3 && low < .1 && high < 1e-3, "sway: old %d: held from %g, moved %g below and %g above", old, v[8], low, high);
      }
      scene_free(s);
    }
  {                                                          /* a drawn material through .glb: darker, glowing, cut out */
    Scene *s = scene_new(0), *q;
    Mtl *m = mat_add(s, "絵");
    unsigned char px[4 * 4 * 4];
    int id = m->id, im, t, h, k, r;
    FOR(i, (int)sizeof px) px[i] = (unsigned char)(i * 7);
    snprintf(p, sizeof p, "%s/toon.png", g_dir), png_save(p, px, 4, 4);
    im = img_load(s, p, err, sizeof err);
    m = mat_get(s, id), t = node_add(m, N_IMAGE), h = node_add(m, N_HSV), k = node_add(m, N_MATH), r = mat_shader(m);
    m->n[t].img = im, m->n[h].in[2].v[0] = .4f, m->n[h].in[4].from = t, m->n[k].v[0] = 14, m->n[k].in[0].from = t, m->n[k].in[0].out = 1, m->n[k].in[1].v[0] = .5f;
    m->n[r].in[KS_BASE].from = h, m->n[r].in[KS_EMIT].from = t, m->n[r].in[KS_EMITS].v[0] = .7f, m->n[r].in[KS_ALPHA].from = k;
    { Data *d = data_get(s, add_mesh_obj(s, "板", prim_grid(2, 2, 1, 1))->data); PUSH(d->mat, d->nmat, id); }
    scene_update(s);
    snprintf(p, sizeof p, "%s/toon.glb", g_dir);
    OK(scene_export(s, p, 0, err, sizeof err), "toon.glb: %s", err);
    q = scene_open(p, err, sizeof err);
    OK(q && q->nm == 1 && q->nim == 1, "toon.glb: %s", err);
    if (q && q->nm == 1) {
      m = &q->m[0], r = mat_shader(m);
      OK(m->n[r].in[KS_EMIT].from >= 0 && near_(m->n[r].in[KS_EMITS].v[0], .7, 1e-5) && m->n[r].in[KS_ALPHA].from >= 0, "toon.glb: glow %g", m->n[r].in[KS_EMITS].v[0]);
      h = m->n[r].in[KS_BASE].from;
      OK(h >= 0 && m->n[h].type == N_HSV && near_(m->n[h].in[2].v[0], .4, 1e-5) && base_img(q, m), "toon.glb: the picture is not darker");
    }
    if (q) scene_free(q);
    scene_free(s);
    snprintf(p, sizeof p, "%s/doll1.vrm", g_dir);
  }
  {
    Scene *s = scene_new(0);
    J *g;
    snprintf(c, sizeof c, "{\"path\":\"%s\",\"pose\":\"dance\"}", p);
    g = j_parse(c, strlen(c), err, sizeof err);
    OK(!scene_import_as(s, p, g, err, sizeof err) && strstr(err, "stand"), "a pose that is not there: %s", err);
    j_free(g), scene_free(s);
  }
  FOR(i, 3) {                                                /* a .vroid: with its .vrm, alone, and something else of that name */
    Scene *s = scene_new(0);
    FILE *f;
    int ok;
    snprintf(p, sizeof p, "%s/%s.vroid", g_dir, i == 1 ? "alone" : "doll1");
    if ((f = fopen(p, "wb"))) fwrite(i == 2 ? "text text" : "PK\3\4 rest", 1, 9, f), fclose(f);
    ok = scene_import(s, p, err, sizeof err);
    OK(i ? !ok && *err : ok && obj_named(s, "Doll"), "%s: %s", p, err);
    scene_free(s);
  }
}
static void t_broken(unsigned seed) {
  static const char *const ext[] = { "b3d", "glb", "obj", "stl", "ply", "png", "hdr", "b3d", "fbx", "dae", "3mf", "blend", "vrm" };     /* the second b3d: not compressed, so that damage gets past the checksum */
  char p[600], err[300];
  Scene *s = scene_new(1), *q;
  uint32_t r = seed * 2654435761u + 1;
#define RND rnd_(&r)
  DO(s, "add", "{\"type\":\"ico_sphere\",\"subdivisions\":1}");
  FOR(i, (int)COUNT(ext)) {
    size_t n = 0;
    char *f;
    snprintf(p, sizeof p, "%s/b%u.%s", g_dir, seed, ext[i]);
    if (!strcmp(ext[i], "vrm")) vrm_make(p, seed & 1, seed >> 1 & 1);
    else if (i < 5 || i > 7) OK(scene_export(s, p, 0, err, sizeof err), "%s: %s", ext[i], err);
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
      if (i < 5 || i >= 7) {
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
  V3 *rest, *mid;
  double top = 0, lag = 0, back = 0, same = 0, dn = 0, tilt = 0;
  PMesh *p = data_get(s, o->data)->m;
  FOR(i, p->nv) p->v[i] = v3(p->v[i].x, .002 * p->v[i].x, p->v[i].y), n = p->v[i].z < (n < 0 ? 9 : p->v[n].z) ? i : n, m = p->v[i].z > p->v[m].z ? i : m;
  p->gen = stamp(), rest = xalloc(sizeof(V3) * (size_t)p->nv), mid = xalloc(sizeof(V3) * (size_t)p->nv), memcpy(rest, p->v, sizeof(V3) * (size_t)p->nv);
  mod_add(o, type_find(mod_def, n_mod_def, "CLOTH"), 0);
  strcpy(f.path, "location"), fc_key(&f, 10, 0, 1), fc_key(&f, 20, 2, 1);
  PUSH(s->fc, s->nfc, f);
  s->set.start = 1, s->set.end = 120, s->gen = stamp();
#undef AT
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
    if (k) used = g_gpu_done;
    FOR(i, r[k]->tx * r[k]->ty) sum += r[k]->cnt[i];
    OK(sum == (double)w * h * 8, "%d: %g paths", k, sum);
    if (k) {
      double d = 0, a = 0;
      FOR(i, w * h * 4) d += fabs(r[k]->acc[i] - r[0]->acc[i]), a += fabs(r[0]->acc[i]);
      OK(d < a * .003, "%d: differs by %g of %g", k, d, a);
    }
  }
  FOR(k, 3) render_free(r[k]);
  if (g_ngpu > 0) OK(used >= 2, "the card made %d pictures of 2", used);
  printf("gpu: %s\n", used ? g_gpu[0].name : "no card, only the processor was tested");
  scene_free(s);
}
static double chance(void) {
  return rand() / (RAND_MAX + 1.);
}
static void t_nodes(int seed) {                             /* materials put together by chance look the same with the card */
  double worst = 0;
  int made = g_gpu_done, tries = 0;
  srand((unsigned)seed + 1);
  g_gpu_least = 1;
  FOR(q, 40) {
    Scene *s = scene_new(0);
    Render *r[2];
    View v;
    int w = 96, h = 64, first = N_IMAGE + (q + seed * 40) % (N_REROUTE - N_IMAGE + 1), had = g_gpu_done, white = 0, glow = q % 5 == 1;
    char log[600] = "";
    Mtl *m;
    double d = 0, a = 0, far_ = 0, k;
    int im = -1;
    FOR(i, 3) s->world.n[0].in[0].v[i] = .5f;
    DO(s, "add", "{\"type\":\"plane\",\"size\":8,\"location\":[0,0,-1]}");
    DO(s, "add", "{\"type\":\"light\",\"energy\":300,\"radius\":0.3,\"location\":[2,-3,4]}");
    if (q % 3 == 1) DO(s, "add", "{\"type\":\"light\",\"kind\":\"SUN\",\"energy\":2,\"location\":[1,1,3]}");
    if (q % 3 == 2) DO(s, "add", "{\"type\":\"light\",\"kind\":\"AREA\",\"energy\":100,\"location\":[-1,0,3]}");
    DO(s, "add", q % 2 ? "{\"type\":\"uv_sphere\"}" : "{\"type\":\"monkey\"}");
    m = mat_add(s, "chance");
    {
      Data *t = data_get(s, obj_get(s, s->active)->data);
      int id = m->id;
      PUSH(t->mat, t->nmat, id);
    }
    {
      unsigned char *f = xalloc(18 + 3 * 16 * 8);            /* TGA */
      f[2] = 2, f[12] = 16, f[14] = 8, f[16] = 24;
      FOR(i, 3 * 16 * 8) f[18 + i] = (unsigned char)(chance() * 256);
      im = img_add(s, "dots", "", f, 18 + 3 * 16 * 8);
      OK(im > 0, "the picture");
    }
    FOR(i, 5) {                                              /* a chain: each may ask those before */
      int ty = !i ? first : N_IMAGE + (int)(chance() * (N_REROUTE - N_IMAGE + 1)), n0 = m->nn, n = node_add(m, ty);
      snprintf(log + strlen(log), sizeof log - strlen(log), " %s", node_def[ty].type);
      white |= ty == N_WHITE;
      if (ty == N_IMAGE || ty == N_ENV) m->n[n].img = MAX(im, 0);
      FOR(z, 6) {
        const ParD *p = &node_def[ty].p[z];
        int c = 1;
        if (!p->key) break;
        for (const char *x = p->items; x && *x; x++) c += *x == '|';
        if (p->kind == P_ENUM || p->kind == P_BOOL) m->n[n].v[z] = floor(chance() * (p->kind == P_BOOL ? 2 : c));
      }
      FOR(z, NIN) if (node_def[ty].in[z].key && node_def[ty].in[z].kind != P_SHADER) {
          if (n0 > 2 && chance() < .4) {
            int c = 1, f = 2 + (int)(chance() * (n0 - 2));
            for (const char *x = node_def[m->n[f].type].out; *x; x++) c += *x == '|';
            m->n[n].in[z].from = f, m->n[n].in[z].out = (int)(chance() * c);
          }
          else if (node_def[ty].in[z].kind != P_VEC) FOR(y, 3) m->n[n].in[z].v[y] *= (float)(.6 + .8 * chance());
        }
    }
    {
      Node *p = &m->n[mat_shader(m)];
      p->in[KS_BASE].from = m->nn - 1;
      if (q % 4 == 0) p->in[KS_BASE].from = 2;
      if (q % 4 == 1) p->in[KS_ROUGH].from = 2;
      if (q % 4 == 2) p->in[KS_METAL].from = 3, p->in[KS_COAT].v[0] = .5f, p->in[KS_COATR].v[0] = .2f;
      if (q % 7 == 3) p->in[KS_TRANS].v[0] = .8f;
      if (q % 7 == 4) p->in[KS_ALPHA].v[0] = .6f;
      if (q % 7 == 5) p->in[KS_SHEEN].v[0] = .7f;
      if (glow) p->in[KS_EMITS].v[0] = 2;
    }
    if (q % 4 == 3) {                                        /* two surfaces mixed, and one more */
      static const int sh[] = { N_EMISSION, N_DIFFUSE, N_GLOSSY, N_GLASS, N_REFRACT, N_TRANSLUCENT, N_TRANSPARENT, N_SSS };
      int a = node_add(m, sh[(int)(chance() * COUNT(sh))]), b = node_add(m, sh[(int)(chance() * COUNT(sh))]), x = node_add(m, N_MIXSH), y = node_add(m, N_ADDSH);
      m->n[x].in[0].v[0] = .5f, m->n[x].in[1].from = a, m->n[x].in[2].from = b, m->n[a].in[0].from = 2;
      m->n[y].in[0].from = x, m->n[y].in[1].from = b;
      m->n[out_node(m, N_OUTPUT)].in[0].from = q % 8 == 3 ? x : y;
      snprintf(log + strlen(log), sizeof log - strlen(log), " | %s %s", node_def[m->n[a].type].type, node_def[m->n[b].type].type);
    }
    if (q % 5 == 2 || q % 5 == 3) {                          /* the sky, or a picture all around */
      int e = node_add(&s->world, q % 5 == 2 ? N_SKY : N_ENV);
      s->world.n[e].img = im, s->world.n[0].in[0].from = e;
      if (s->world.n[0].type != N_BACKGROUND) s->world.n[0].in[0].from = -1, s->world.n[1].in[0].from = e;
      strcat(log, q % 5 == 2 ? " | sky" : " | around");
    }
    if (q % 2) {
      PMesh *g = data_get(s, obj_get(s, s->active)->data)->m;
      g->col = xrealloc(g->col, sizeof *g->col * 4 * (size_t)g->nc);
      FOR(i, g->nc * 4) g->col[i] = (float)chance();
      g->gen = stamp();
    }
    DO(s, "add", "{\"type\":\"camera\",\"location\":[0,-4.2,1.2]}");
    obj_get(s, s->camera)->rot[0] = 1.33;
    scene_update(s), view_camera(s, obj_get(s, s->camera), w, h, &v);
    FOR(z, 2) {
      render_device(z ? "auto" : "cpu");
      r[z] = render_new(s, &v, w, h, ST_RENDER, 8, 0);
      while (!render_step(r[z], 0)) {}
    }
    FOR(i, w * h) {
      double e = 0;
      FOR(c, 4) {
        double x = r[0]->acc[i * 4 + c], y = r[1]->acc[i * 4 + c];
        e += fabs(x - y), a += fabs(x);
      }
      d += e, far_ += e > .05;
    }
    k = d / fmax(a, 1e-9), far_ /= w * h, a = 0;
    FOR(i, w * h) a += r[0]->ids[i] >= 0;
    OK(a > w * h * .4, "%d: only %g points show something", q, a);
    if (getenv("B3D_LOG")) FOR(z, 2) {
      char f[600];
      unsigned char *x = render_rgba(r[z], 1);
      snprintf(f, sizeof f, "%s/n%d_%d.png", g_dir, q, z), png_save(f, x, w, h), free(x);
    }
    if (g_ngpu > 0) OK(g_gpu_done == had + 1, "%d: the card did not do it:%s", q, log);
    if (getenv("B3D_LOG")) printf("%2d %8.5f %6.4f%s%s\n", q, k, far_, log, white ? " (white)" : "");
    OK(white || k < .02, "%d: differs by %g, %g of the points:%s", q, k, far_, log);
    if (!white) worst = fmax(worst, k);
    tries++;
    render_free(r[0]), render_free(r[1]), scene_free(s);
  }
  printf("%d of %d with the card, differing by %g at most\n", g_gpu_done - made, tries, worst);
  g_gpu_least = 4e5;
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
  "q = bmesh.new(); bmesh.ops.create_grid(q, x_segments=40, y_segments=40, size=1); q.faces.ensure_lookup_table(); a = len(q.faces); bmesh.ops.delete(q, geom=q.faces[:a // 2], context='FACES'); assert len(q.faces) == a - a // 2 and all(v.link_faces for v in q.verts) and all(e.link_faces for e in q.edges); q.free()\n"
  "bm.to_mesh(me); bm.free(); o = bpy.data.objects.new('柱', me); bpy.context.collection.objects.link(o)\n"
  "for f, z in ((1, 1), (41, 3)):\n    c.location.z = z; c.keyframe_insert('location', frame=f)\n"
  "bpy.context.scene.frame_set(21); near(c.location.z, 2); bpy.context.scene.frame_set(1)\n"
  "bpy.ops.object.text_add(); t = bpy.context.object; t.data.body = 'あA'; t.data.extrude = .1; bpy.context.view_layer.update()\nassert t.dimensions.x > .5 and t.dimensions.z > .1, t.dimensions\n"
  "m = c.modifiers.new('Cloth', 'CLOTH'); m.settings.mass = .3; m.wind = (1, 0, 0); near(m.wind[0], 1); m.settings.air_damping = 2; near(m.air_damping, 2); c.modifiers.remove(m)\n"
  "bpy.ops.mesh.primitive_human_add(hair='twin', motion='walk'); assert len(bpy.data.objects) > 10\n"
  "bpy.ops.object.camera_add(location=(6, -6, 4)); bpy.context.scene.camera = bpy.context.object\n"
  "r = bpy.context.scene.render; r.resolution_x = 64; r.resolution_y = 36; bpy.context.scene.cycles.samples = 2; r.filepath = D + '/py.png'; bpy.ops.render.render(write_still=True)\n"
  "try: bpy.ops.mesh.nonsense()\nexcept AttributeError: pass\nelse: assert 0\n"
  "import vroid, struct, zipfile, io\nP = vroid._PB\n"
  "def msg(*f):\n    m = P()\n    for n, v in f:\n        if isinstance(v, float): m.set_num(n, v)\n        else: m.add(n, v) if isinstance(v, P) else m.f.append([n, 2, v])\n    return m\n"
  "def model(path, wide):\n    i = b'c' * 40; head = msg((2, b'piece.transferable'))\n"
  "    piece = msg((1, head), (2, b'TransferableType.N00.Tops'), (3, msg((2, msg((2, msg((1, i), (3, msg((1, .5), (2, .25), (3, 1.0), (4, 1.0))))))), (5, msg((2, msg((1, b'Wide'), (2, wide))))))))\n"
  "    group = msg((1, msg((2, b'group.transferablegroup'))), (2, b'TransferableGroupType.N00.Tops'), (4, msg((2, b'piece.transferable'))), (5, msg((1, b'BlendShape_BlendShape.x.Wide'), (2, b'piece.transferable'), (3, msg((1, b'Wide'))))))\n"
  "    data = msg((4, piece), (5, group)).raw()\n"
  "    with zipfile.ZipFile(path, 'w') as z: z.writestr('meta.json', '{}'); z.writestr('v1model/meta.json', '{}'); z.writestr('v1model/data.bin', data)\n    return data\n"
  "raw = model(D + '/a.vroid', 10.0); model(D + '/b.vroid', 70.0)\nv = vroid.VRoid(D + '/a.vroid'); assert list(v.parts) == ['Tops'], list(v)\n"
  "near(v['Tops']['Wide'], 10); v.save(D + '/c.vroid'); assert zipfile.ZipFile(D + '/c.vroid').read('v1model/data.bin') == raw\n"
  "v['Tops']['Wide'] = 33; v.save(D + '/c.vroid'); near(vroid.VRoid(D + '/c.vroid')['Tops']['Wide'], 33)\n"
  "v.put(vroid.VRoid(D + '/b.vroid')['Tops']); assert list(v.parts) == ['Tops']; near(v['Tops']['Wide'], 70); v.put(v['Tops'], another=True); assert list(v.parts) == ['Tops', 'Tops#2']\n"
  "v['Tops#2']['Wide'] = 5; near(v['Tops']['Wide'], 70); v.save(D + '/c.vroid'); w = vroid.VRoid(D + '/c.vroid'); near(w['Tops#2']['Wide'], 5); near(w['Tops']['Wide'], 70)\n"
  "try: v['Tops']['Nope'] = 1\nexcept KeyError: pass\nelse: assert 0\n"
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
  else if (!strcmp(g, "files")) t_files(), t_vrm(), t_sparse(), t_same();
  else if (!strcmp(g, "kept")) t_kept();
  else if (!strcmp(g, "small")) t_small();
  else if (!strcmp(g, "poses")) t_poses();
  else if (!strcmp(g, "broken")) t_broken(argc > 3 ? (unsigned)atoi(argv[3]) : 1);
  else if (!strcmp(g, "human")) t_human(argc > 3 ? atoi(argv[3]) : 0);
  else if (!strcmp(g, "light")) t_light();
  else if (!strcmp(g, "gpu")) t_gpu();
  else if (!strcmp(g, "nodes")) t_nodes(argc > 3 ? atoi(argv[3]) : 0);
  else if (!strcmp(g, "film")) t_film();
  else if (!strcmp(g, "py") && argc > 3) t_py(argv[3]);
  else return printf("no group %s\n", g), 2;
  printf("%-7s %4d checks, %d failed, %.1f s\n", g, g_n, g_bad, clock_s() - t);
  return g_bad > 0;
}
