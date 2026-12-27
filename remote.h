/**********************************************************************
    remote.h - rendering on another PC through a shared folder

    INTERNAL TESTING ONLY, not part of the release: off unless [Remote] folder is
    set in plugcfg\gpurender.ini. The plugin (grRemoteRender) writes the
    scene to the folder; "grtest --serve <folder>" on the other PC renders it
    and writes the image back. Files only, no network connection of its own.

    Every file is a packet: a header, the data, and the header's number again at
    the end, so a half-written file is never taken for a whole one. Large
    arrays (textures, sky, triangles) are files named after their contents and
    are only written once.
 **********************************************************************/
#ifndef GR_REMOTE_H
#define GR_REMOTE_H
#include <windows.h>
#include <stdio.h>
#include <map>
#include <string>
#include <vector>
#include "progress.h"

struct GrPacketHead { unsigned magic, seq; unsigned long long bytes; };
#define GR_PACKET 0x4b505247u      // "GRPK"

inline bool grPut(const std::string& path, unsigned seq, const void* data, size_t bytes)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    GrPacketHead h = { GR_PACKET, seq, bytes };
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1;
    const char* p = (const char*)data;
    for (size_t at = 0; ok && at < bytes; at += 1 << 20)
        ok = fwrite(p + at, bytes - at < (1 << 20) ? bytes - at : 1 << 20, 1, f) == 1;
    ok = ok && fwrite(&seq, sizeof(seq), 1, f) == 1;
    return fclose(f) == 0 && ok;
}

// False: not there, or not completely written yet. minSeq: older ones don't count.
inline bool grGet(const std::string& path, unsigned minSeq, std::vector<char>& data, unsigned& seq)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    GrPacketHead h;
    unsigned end = 0;
    bool ok = fread(&h, sizeof(h), 1, f) == 1 && h.magic == GR_PACKET && h.seq >= minSeq && h.bytes < 0x7fffffffull;
    if (ok)
    {
        data.resize((size_t)h.bytes);
        for (size_t at = 0; ok && at < data.size(); at += 1 << 20)
            ok = fread(&data[at], data.size() - at < (1 << 20) ? data.size() - at : 1 << 20, 1, f) == 1;
        ok = ok && fread(&end, sizeof(end), 1, f) == 1 && end == h.seq;
        seq = h.seq;
    }
    fclose(f);
    return ok;
}

struct GrRemoteJob
{
    unsigned api, layout[GRC_LAYOUT_COUNT];
    int width, height, aa, wantAov;
    float noise, timeLimit;
    int bucketMode, wavefront;
    GrKey blob[GRS_ARRAYS];               // 0: the array follows in this file (or is empty)
    unsigned long long bytes[GRS_ARRAYS];
};
struct GrRemoteResult { int result; GrcRenderStats stats; char err[512]; };

inline std::string grJobFile(const std::string& dir, const char* kind, unsigned id)
{
    char b[64];
    sprintf(b, "\\%s_%08x.bin", kind, id);
    return dir + b;
}
inline std::string grBlobFile(const std::string& dir, GrKey k)
{
    char b[64];
    sprintf(b, "\\blob_%08x%08x.bin", (unsigned)(k >> 32), (unsigned)k);
    return dir + b;
}

// As a back end's grcRender. GRC_ERROR also when nobody answers.
inline int grRemoteRender(const std::string& dir, const RtScene& scene, int w, int h, int aa, float noise,
                          const GrcOptions& opt, float* rgba, GrcProgressFn progress, void* user,
                          char* err, int errLen, GrcRenderStats* stats)
{
    RtScene s = scene;
    const void** ptr[GRS_ARRAYS];
    size_t bytes[GRS_ARRAYS];
    grsArrays(s, ptr, bytes);
    GrRemoteJob j;
    memset(&j, 0, sizeof(j));
    j.api = GRC_API_VERSION;
    grcLayoutSizes(j.layout);
    j.width = w; j.height = h; j.aa = aa; j.wantAov = opt.aov ? 1 : 0;
    j.noise = noise; j.timeLimit = opt.timeLimit; j.bucketMode = opt.bucketMode; j.wavefront = opt.wavefront;
    std::vector<char> pkt(sizeof(j) + sizeof(RtScene));
    for (int k = 0; k < GRS_ARRAYS; k++)
    {
        j.bytes[k] = bytes[k];
        if (!bytes[k]) continue;
        if (bytes[k] < (1 << 18)) { const char* p = (const char*)*ptr[k]; pkt.insert(pkt.end(), p, p + bytes[k]); continue; }
        j.blob[k] = grHash(*ptr[k], bytes[k]);
        std::string path = grBlobFile(dir, j.blob[k]);
        WIN32_FILE_ATTRIBUTE_DATA a;
        unsigned long long have = 0;
        if (GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &a)) have = ((unsigned long long)a.nFileSizeHigh << 32) | a.nFileSizeLow;
        if (have != bytes[k] + sizeof(GrPacketHead) + sizeof(unsigned) && !grPut(path, 1, *ptr[k], bytes[k]))
        {
            _snprintf(err, errLen, "remote: can't write to %s", dir.c_str());
            return GRC_ERROR;
        }
    }
    memcpy(&pkt[0], &j, sizeof(j));
    memcpy(&pkt[sizeof(j)], &s, sizeof(s));
    const unsigned id = GetTickCount() ^ (GetCurrentProcessId() << 16);
    const std::string job = grJobFile(dir, "job", id), prg = grJobFile(dir, "prg", id), res = grJobFile(dir, "res", id),
                      stop = grJobFile(dir, "stop", id);
    if (!grPut(job, 1, &pkt[0], pkt.size())) { _snprintf(err, errLen, "remote: can't write to %s", dir.c_str()); return GRC_ERROR; }

    std::vector<char> in;
    std::vector<unsigned char> ver(h, 0);
    unsigned seq = 0;
    int rows = 0, r = GRC_ERROR;
    bool stopping = false;
    const DWORD t0 = GetTickCount();
    DWORD last = t0;
    for (;;)
    {
        Sleep(100);
        unsigned q;
        if (grGet(res, 1, in, q) && in.size() >= sizeof(GrRemoteResult))
        {
            GrRemoteResult rr;
            memcpy(&rr, &in[0], sizeof(rr));
            const size_t np = (size_t)w * h * 4 * sizeof(float), na = opt.aov ? (size_t)w * h * scene.numAov * 3 * sizeof(float) : 0;
            r = rr.result;
            if (stats) *stats = rr.stats;
            _snprintf(err, errLen, "%s", rr.err);
            if (r != GRC_ERROR && in.size() == sizeof(rr) + np + na)
            {
                memcpy(rgba, &in[sizeof(rr)], np);
                if (na) memcpy(opt.aov, &in[sizeof(rr) + np], na);
                for (int y = 0; y < h; y++) ver[y] = (unsigned char)(ver[y] % 255 + 1);
                if (progress) progress(user, rgba, &ver[0], h);
            }
            else if (r != GRC_ERROR) { r = GRC_ERROR; _snprintf(err, errLen, "remote: the result has the wrong size"); }
            break;
        }
        if (GetTickCount() - last > 700 && grGet(prg, seq + 1, in, q) && in.size() >= sizeof(int))
        {
            last = GetTickCount();
            seq = q;
            memcpy(&rows, &in[0], sizeof(int));
            if (in.size() == sizeof(int) + (size_t)w * h * 4 * sizeof(float))
            {
                memcpy(rgba, &in[sizeof(int)], in.size() - sizeof(int));
                for (int y = 0; y < h; y++) ver[y] = (unsigned char)(ver[y] % 255 + 1);
            }
        }
        if (!stopping && progress && !progress(user, rgba, &ver[0], rows)) { stopping = true; grPut(stop, 1, "x", 1); }
        // Nobody took the job, or the other PC went silent.
        if (GetTickCount() - (seq ? last : t0) > (seq ? 60000u : 15000u))
        {
            _snprintf(err, errLen, seq ? "remote: the other PC stopped answering" : "remote: nobody answers (is grtest --serve running?)");
            break;
        }
    }
    DeleteFileA(job.c_str()); DeleteFileA(prg.c_str()); DeleteFileA(res.c_str()); DeleteFileA(stop.c_str());
    if (stopping && r == GRC_ERROR) r = GRC_ABORTED;
    return r;
}

// The other PC's side.
struct GrServeProgress { std::string prg, stop; unsigned seq; DWORD last; int w, h; };
inline int __cdecl grServeProgress(void* user, const float* rgba, const unsigned char*, int rows)
{
    GrServeProgress& p = *(GrServeProgress*)user;
    if (GetTickCount() - p.last < 1500) return 1;
    // Small images are shown while they render; large ones only the progress.
    const size_t n = (size_t)p.w * p.h <= 1100000 ? (size_t)p.w * p.h * 4 * sizeof(float) : 0;
    std::vector<char> b(sizeof(int) + n);
    memcpy(&b[0], &rows, sizeof(int));
    if (n) memcpy(&b[sizeof(int)], rgba, n);
    grPut(p.prg, ++p.seq, &b[0], b.size());
    p.last = GetTickCount();
    return GetFileAttributesA(p.stop.c_str()) == INVALID_FILE_ATTRIBUTES ? 1 : 0;
}

inline void grRemoteServe(const std::string& dir, GrcRenderFn render)
{
    std::map<GrKey, std::vector<char> > blobs;     // arrays already read
    size_t held = 0;
    printf("Waiting for renders in %s (Ctrl+C ends it)\n", dir.c_str());
    for (;;)
    {
        Sleep(100);
        WIN32_FIND_DATAA fd;
        HANDLE fh = FindFirstFileA((dir + "\\job_*.bin").c_str(), &fd);
        if (fh == INVALID_HANDLE_VALUE) continue;
        FindClose(fh);
        unsigned id = 0, q;
        std::vector<char> in;
        if (sscanf(fd.cFileName, "job_%x.bin", &id) != 1 || !grGet(dir + "\\" + fd.cFileName, 1, in, q)) continue;
        DeleteFileA((dir + "\\" + fd.cFileName).c_str());
        const DWORD t0 = GetTickCount();
        GrServeProgress p;
        p.prg = grJobFile(dir, "prg", id); p.stop = grJobFile(dir, "stop", id); p.seq = 1; p.last = 0; p.w = p.h = 0;
        int zero = 0;
        grPut(p.prg, 1, &zero, sizeof(zero));                 // "got it"
        GrRemoteResult rr;
        memset(&rr, 0, sizeof(rr));
        rr.result = GRC_ERROR;
        GrRemoteJob j;
        unsigned mine[GRC_LAYOUT_COUNT];
        grcLayoutSizes(mine);
        std::vector<char> outv(sizeof(rr));
        std::vector<std::vector<char> > inside(GRS_ARRAYS);
        if (in.size() < sizeof(j) + sizeof(RtScene)) strcpy(rr.err, "remote: bad job");
        else
        {
            memcpy(&j, &in[0], sizeof(j));
            if (j.api != GRC_API_VERSION || memcmp(j.layout, mine, sizeof(mine)) != 0) strcpy(rr.err, "remote: the two PCs run different builds");
            else
            {
                RtScene s;
                memcpy(&s, &in[sizeof(j)], sizeof(s));
                const void** ptr[GRS_ARRAYS];
                size_t bytes[GRS_ARRAYS];
                grsArrays(s, ptr, bytes);
                size_t at = sizeof(j) + sizeof(RtScene);
                bool ok = true;
                if (held > (size_t)6 << 30) { blobs.clear(); held = 0; }
                for (int k = 0; k < GRS_ARRAYS && ok; k++)
                {
                    const size_t n = (size_t)j.bytes[k];
                    *ptr[k] = NULL;
                    if (!n) continue;
                    if (!j.blob[k])
                    {
                        ok = at + n <= in.size();
                        if (ok) { inside[k].assign(in.begin() + at, in.begin() + at + n); *ptr[k] = &inside[k][0]; at += n; }
                        continue;
                    }
                    std::vector<char>& b = blobs[j.blob[k]];
                    if (b.size() != n)
                    {
                        ok = grGet(grBlobFile(dir, j.blob[k]), 1, b, q) && b.size() == n;
                        held += n;
                    }
                    if (ok) *ptr[k] = &b[0];
                    else blobs.erase(j.blob[k]);
                }
                if (!ok) strcpy(rr.err, "remote: a part of the scene is missing");
                else
                {
                    const double read = (GetTickCount() - t0) / 1000.0;
                    p.w = j.width; p.h = j.height;
                    std::vector<float> rgba((size_t)j.width * j.height * 4, 0.0f), aov(j.wantAov ? (size_t)j.width * j.height * s.numAov * 3 : 0, 0.0f);
                    GrcOptions o;
                    memset(&o, 0, sizeof(o));
                    o.bucketMode = j.bucketMode; o.wavefront = j.wavefront; o.timeLimit = j.timeLimit;
                    o.aov = aov.empty() ? NULL : &aov[0];
                    const DWORD t1 = GetTickCount();
                    rr.result = render(&s, j.width, j.height, j.aa, j.noise, &o, &rgba[0], grServeProgress, &p, rr.err, sizeof(rr.err), &rr.stats);
                    printf("%d x %d, AA %d: read %.1f s, rendered %.2f s (program %d)%s%s\n", j.width, j.height, j.aa, read,
                           (GetTickCount() - t1) / 1000.0, rr.stats.level, rr.err[0] ? ": " : "", rr.err);
                    const char* a = (const char*)&rgba[0];
                    outv.insert(outv.end(), a, a + rgba.size() * sizeof(float));
                    if (!aov.empty()) { a = (const char*)&aov[0]; outv.insert(outv.end(), a, a + aov.size() * sizeof(float)); }
                }
            }
        }
        if (rr.err[0]) printf("%s\n", rr.err);
        memcpy(&outv[0], &rr, sizeof(rr));
        grPut(grJobFile(dir, "res", id), 1, &outv[0], outv.size());
    }
}
#endif
