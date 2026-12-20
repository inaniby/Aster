/* v0.23.5-dev: does Aster's struct ABI actually agree with C?
 *
 * Linked statically against examples/c_struct_abi.ast (built with
 * `aster build-obj`), this program exercises both directions of all three
 * AAPCS64 composite classes:
 *
 *   <= 8 bytes   one general-purpose register
 *   9..16 bytes  two consecutive general-purpose registers
 *   > 16 bytes   a caller-made copy; a >16-byte result returns through X8
 *   HFA          1-4 members of one FP type in consecutive S/D registers
 *                (four doubles = 32 bytes still registers, no sret);
 *                array/nested members flatten into the same class
 *
 * The C compiler is a witness here, not a tool in the pipeline: Aster compiles
 * its own half and owns every byte of it.
 */
#include <stdint.h>
#include <stdio.h>

/* The three classes, spelled the way C spells them. Field types match Aster's
   exactly: i32 -> int32_t, i64 -> int64_t. */
struct P { int32_t x, y; };                /*  8 bytes: one register       */
struct T { int32_t a, b, c; };             /* 12 bytes: a register pair    */
struct B { int64_t a, b, c; };             /* 24 bytes: a caller-made copy */
struct H2d { double a, b; };               /* HFA: d0/d1                   */
struct H3f { float a, b, c; };             /* HFA: s0/s1/s2                */
struct H4d { double a, b, c, d; };         /* HFA: d0-d3                   */
struct HArr { double v[2]; };              /* HFA through an array member  */
struct HNest { struct H2d h; double c; };  /* HFA through a nested member  */

/* --- the Aster half (examples/c_struct_abi.ast) ------------------------- */
extern int32_t aster_sum_p(struct P p);
extern int32_t aster_sum_t(struct T t);
extern int64_t aster_sum_b(struct B b);
extern struct P aster_mk_p(int32_t v);
extern struct T aster_mk_t(int32_t v);
extern struct B aster_mk_b(int64_t v);
extern int32_t aster_call_c_p(void);
extern int32_t aster_call_c_t(void);
extern int64_t aster_call_c_b(void);
extern int64_t aster_call_c_mk_b(int64_t v);
extern int64_t aster_sum_h2d(struct H2d h);
extern struct H2d aster_mk_h2d(double v);
extern int64_t aster_sum_h3f(struct H3f h);
extern struct H3f aster_mk_h3f(float v);
extern int64_t aster_sum_h4d(struct H4d h);
extern struct H4d aster_mk_h4d(double v);
extern int64_t aster_sum_harr(struct HArr h);
extern int64_t aster_sum_hnest(struct HNest h);
extern int64_t aster_call_c_h2d(void);
extern int64_t aster_call_c_mk_h4d(double v);

/* --- the C half, imported by the Aster half ----------------------------- */
int32_t c_sum_p(struct P p) { return p.x + p.y; }
int32_t c_sum_t(struct T t) { return t.a + t.b + t.c; }
int64_t c_sum_b(struct B b) { return b.a + b.b + b.c; }
struct B c_mk_b(int64_t v) {
    struct B r;
    r.a = v; r.b = v + 1; r.c = v + 2;
    return r;
}
int64_t c_sum_h2d(struct H2d h) { return (int64_t)(h.a * 10 + h.b); }
struct H4d c_mk_h4d(double v) {
    struct H4d r;
    r.a = v; r.b = v + 1; r.c = v + 2; r.d = v + 3;
    return r;
}

static int failures = 0;
static void expect(const char *what, long long got, long long want) {
    printf("%-26s got=%-12lld expected=%lld\n", what, got, want);
    if (got != want) ++failures;
}

int main(void) {
    struct P p; p.x = 3; p.y = 4;
    struct T t; t.a = 5; t.b = 6; t.c = 7;
    struct B b; b.a = 100; b.b = 200; b.c = 300;

    /* C -> Aster: a composite argument in each class. */
    expect("c->aster arg  8B", aster_sum_p(p), 7);
    expect("c->aster arg 12B", aster_sum_t(t), 18);
    expect("c->aster arg 24B", aster_sum_b(b), 600);

    /* C -> Aster: a composite result in each class — the 24-byte one comes
       back through the buffer C hands over in X8. */
    struct P rp = aster_mk_p(9);
    struct T rt = aster_mk_t(9);
    struct B rb = aster_mk_b(1000);
    expect("c->aster ret  8B .x", rp.x, 9);
    expect("c->aster ret  8B .y", rp.y, 10);
    expect("c->aster ret 12B .a", rt.a, 9);
    expect("c->aster ret 12B .b", rt.b, 10);
    expect("c->aster ret 12B .c", rt.c, 11);
    expect("c->aster ret 24B .a", rb.a, 1000);
    expect("c->aster ret 24B .b", rb.b, 1001);
    expect("c->aster ret 24B .c", rb.c, 1002);

    /* HFA in both directions. */
    struct H2d h2 = {1.5, 2.0};
    struct H3f h3 = {1.0f, 2.0f, 3.0f};
    struct H4d h4 = {1.0, 2.0, 3.0, 4.0};
    struct HArr ha = {{1.5, 2.0}};
    struct HNest hn = {{1.0, 2.0}, 3.0};
    expect("c->aster HFA h2d", aster_sum_h2d(h2), 17);
    expect("c->aster HFA h3f", aster_sum_h3f(h3), 123);
    expect("c->aster HFA h4d", aster_sum_h4d(h4), 1234);
    expect("c->aster HFA array", aster_sum_harr(ha), 17);
    expect("c->aster HFA nested", aster_sum_hnest(hn), 123);
    struct H2d rh2 = aster_mk_h2d(3.0);
    expect("c->aster HFA ret h2d", (long long)(rh2.a * 10 + rh2.b), 33);
    struct H3f rh3 = aster_mk_h3f(4.0f);
    expect("c->aster HFA ret h3f", (long long)(rh3.a * 100 + rh3.b * 10 + rh3.c), 456);
    struct H4d rh4 = aster_mk_h4d(5.0);
    expect("c->aster HFA ret h4d", (long long)(rh4.a * 1000 + rh4.b * 100 + rh4.c * 10 + rh4.d), 5678);
    expect("aster->c HFA h2d", aster_call_c_h2d(), 17);
    expect("aster->c HFA ret h4d", aster_call_c_mk_h4d(5.0), 5678);

    /* Aster -> C: the same three classes in the other direction. */
    expect("aster->c arg  8B", aster_call_c_p(), c_sum_p(p));
    expect("aster->c arg 12B", aster_call_c_t(), c_sum_t(t));
    expect("aster->c arg 24B", aster_call_c_b(), c_sum_b(b));
    expect("aster->c ret 24B sret", aster_call_c_mk_b(1000), 3003);

    if (failures) { printf("FAIL: %d struct ABI mismatch(es)\n", failures); return 1; }
    puts("PASS: Aster and C agree on 8/12/24-byte composites and HFAs in both directions");
    return 0;
}
