// Desktop preview of the first-person weapon view. Runs the same mesh, pose,
// animation, sorting and lighting code as the shim and prints projected quads:
//   frame <name>
//   q x0 y0 x1 y1 x2 y2 x3 y3 r g b
// tools/preview_weapons.py turns that into images.
#include <stdio.h>

#include "../native/weapon_view.h"

int main(int argc, char** argv) {
    const int W = 1280, H = 576;
    wv::Mat4 proj = wv::perspective(60.0f * 3.14159265f / 180.0f, (float)W / H, 0.02f, 10.0f);
    struct Shot { int tool; float useT; float switchT; float walk; float bob; const char* name; };
    const Shot shots[] = {
        {wv::SLEDGE, 10, -1, 0, 0, "sledge"}, {wv::SLEDGE, 0.05f, -1, 0, 0, "sledge-lift"},
        {wv::SLEDGE, 0.09f, -1, 0, 0, "sledge-windup"}, {wv::SLEDGE, 0.14f, -1, 0, 0, "sledge-chop"},
        {wv::SLEDGE, 0.30f, -1, 0, 0, "sledge-recover"}, {wv::ROCKET, 0.6f, -1, 0, 0, "rocket-reload"},
        {wv::SLEDGE, 0.19f, -1, 0, 0, "sledge-hit"}, {wv::GUN, 10, -1, 0, 0, "gun"},
        {wv::GUN, 0.0f, -1, 0, 0, "gun-recoil"}, {wv::SHOTGUN, 10, -1, 0, 0, "shotgun"},
        {wv::SHOTGUN, 0.30f, -1, 0, 0, "shotgun-pump"}, {wv::PIPEBOMB, 10, -1, 0, 0, "pipebomb"},
        {wv::BOMB, 10, -1, 0, 0, "bomb"}, {wv::BOMB, 0.11f, -1, 0, 0, "bomb-place"},
        {wv::ROCKET, 10, -1, 0, 0, "rocket"}, {wv::GUN, 10, 0.12f, 0, 0, "switching"},
        {wv::GUN, 10, -1, 1, 1.2f, "gun-walk"},
    };
    wv::Mesh meshes[wv::COUNT];
    for (int i = 0; i < wv::COUNT; ++i) wv::buildMesh(kWeapons[i], meshes[i]);
    for (const Shot& s : shots) {
        wv::Anim a;
        a.tool = a.want = s.tool;
        a.useT = s.useT;
        a.switchT = s.switchT;
        a.walk = s.walk;
        a.bob = s.bob;
        const wv::Mesh& mesh = meshes[s.tool - 1];
        wv::Mat4 m = wv::pose(a);
        uint16_t* order = (uint16_t*)malloc(2 * mesh.faces);
        float* key = (float*)malloc(4 * mesh.faces);
        int n = wv::sortFaces(mesh, m, order, key);
        printf("frame %s %d\n", s.name, n);
        for (int i = 0; i < n; ++i) {
            const wv::Vertex* v = mesh.verts + order[i] * 4;
            float nrm[3], l;
            wv::xformDir(m, v[0].nrm, nrm);
            float len = sqrtf(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
            for (float& c : nrm) c /= len;
            wv::light(nrm, &l);
            printf("q");
            for (int q = 0; q < 4; ++q) {
                float c[3], clip[4];
                wv::xformPoint(m, v[q].pos, c);
                for (int r = 0; r < 4; ++r)
                    clip[r] = proj.m[r] * c[0] + proj.m[4 + r] * c[1] + proj.m[8 + r] * c[2] + proj.m[12 + r];
                printf(" %.1f %.1f", (clip[0] / clip[3] * 0.5f + 0.5f) * W, (0.5f - clip[1] / clip[3] * 0.5f) * H);
            }
            printf(" %d %d %d\n", (int)fminf(255, v[0].col[0] * l), (int)fminf(255, v[0].col[1] * l),
                   (int)fminf(255, v[0].col[2] * l));
        }
        free(order);
        free(key);
    }
    (void)argc; (void)argv;
    return 0;
}
