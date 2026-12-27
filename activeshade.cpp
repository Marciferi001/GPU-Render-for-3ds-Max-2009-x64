/**********************************************************************
    activeshade.cpp - interactive rendering
 **********************************************************************/
#include "gpurender.h"

//---------------------------------------------------------------------
// ActiveShade (interactive rendering). Max asks the renderer for
// IInteractiveRender; while a session is open GPU Render watches the
// scene (references to every node: moves, object, modifier, material and
// light edits), the time and the viewport's view, and re-renders: first a
// quick pass (1 sample per pixel, 1 path, denoised), then, once nothing
// changes, a pass with the panel's settings. Renders run on Max's main
// thread from a 100 ms timer. Not watched: Environment / exposure /
// render settings - use ActiveShade's render button after changing those.
//---------------------------------------------------------------------
// ActiveShade activity log: %TEMP%\gpurender_activeshade.txt, one line per
// event (what asked for an update, each pass and how long it took).
static void GrIrNote(const TCHAR* fmt, ...)
{
    TCHAR path[MAX_PATH];
    DWORD n = GetTempPath(MAX_PATH, path);
    if (n == 0 || n > MAX_PATH - 40) return;
    _tcscat(path, _T("gpurender_activeshade.txt"));
    FILE* f = _tfopen(path, _T("a"));
    if (!f) return;
    _ftprintf(f, _T("%10u "), GetTickCount());
    va_list a;
    va_start(a, fmt);
    _vftprintf(f, fmt, a);
    va_end(a);
    _ftprintf(f, _T("\n"));
    fclose(f);
}

class GrSceneWatch : public ReferenceMaker
{
public:
    // Every node, then every material on them (a material edit does not
    // reach the node's dependents).
    std::vector<RefTargetHandle> nodes;
    bool* dirty;
    bool* restale;
    const bool* busy;
    GrSceneWatch(bool* d, bool* r, const bool* b) : dirty(d), restale(r), busy(b) {}
    ~GrSceneWatch() { DeleteAllRefs(); }
    int NumRefs() { return (int)nodes.size(); }
    RefTargetHandle GetReference(int i) { return i >= 0 && i < (int)nodes.size() ? nodes[i] : NULL; }
    void SetReference(int i, RefTargetHandle r) { if (i >= 0 && i < (int)nodes.size()) nodes[i] = r; }
    RefResult NotifyRefChanged(Interval, RefTargetHandle target, PartID& part, RefMessage msg)
    {
        if (msg == REFMSG_TARGET_DELETED)        // its pointer is no good from here on
        {
            for (size_t i = 0; i < nodes.size(); i++) if (nodes[i] == target) nodes[i] = NULL;
            *restale = true;
        }
        if (*busy) return REF_SUCCEED;           // our own export touching the scene
        // Object cache: a node whose shape (or mapping) changed is exported again.
        if (msg == REFMSG_CHANGE && target && target->SuperClassID() == BASENODE_CLASS_ID
            && (part & (PART_GEOM | PART_TOPO | PART_TEXMAP | PART_VERTCOLOR | PART_DISP_APPROX)))
            gGeomDirty.insert(static_cast<INode*>(target));
        if (msg == REFMSG_TARGET_DELETED || msg == REFMSG_SUBANIM_STRUCTURE_CHANGED) gGeomDirtyAll = true;
        if (msg == REFMSG_CHANGE && (part & ~(PART_DISPLAY | PART_SELECT)) == 0) return REF_SUCCEED;
        if (msg == REFMSG_CHANGE || msg == REFMSG_TARGET_DELETED || msg == REFMSG_NODE_MATERIAL_CHANGED
            || msg == REFMSG_SUBANIM_STRUCTURE_CHANGED || msg == REFMSG_NODE_RENDERING_PROP_CHANGED)
        {
            if (!*dirty) GrIrNote(_T("change: message 0x%x, part 0x%x"), (unsigned)msg, (unsigned)part);
            *dirty = true;
        }
        if (msg == REFMSG_NODE_MATERIAL_CHANGED) *restale = true;   // watch the new material
        return REF_SUCCEED;
    }
    static void Collect(INode* n, std::vector<INode*>& all)
    {
        for (int i = 0; n && i < n->NumberOfChildren(); i++)
        {
            all.push_back(n->GetChildNode(i));
            Collect(n->GetChildNode(i), all);
        }
    }
    void Watch(INode* root)
    {
        DeleteAllRefs();
        std::vector<INode*> all;
        Collect(root, all);
        std::vector<RefTargetHandle> refs(all.begin(), all.end());
        for (size_t i = 0; i < all.size(); i++)
        {
            Mtl* m = all[i]->GetMtl();
            if (m && std::find(refs.begin() + all.size(), refs.end(), (RefTargetHandle)m) == refs.end()) refs.push_back(m);
        }
        nodes.assign(refs.size(), (RefTargetHandle)NULL);
        for (size_t i = 0; i < refs.size(); i++) ReplaceReference((int)i, refs[i]);
    }
};

class GrIRender : public IInteractiveRender, public RedrawViewsCallback
{
public:
    GPURenderer* rend;
    HWND owner;
    IIRenderMgr* mgr;
    Bitmap* bmp;
    INode* scene;
    bool useViewNode;
    INode* viewNode;
    ViewExp* vpt;
    Box2 region;
    std::vector<DefaultLight> defl;
    IRenderProgressCallback* prog;
    GrSceneWatch* watch;
    bool dirty, refine, busy, restale, session;
    UINT_PTR timer;
    DWORD doneAt;                 // when the last pass finished
    Matrix3 lastTM; float lastFov; BOOL lastPersp; TimeValue lastT; size_t lastSum;
    static GrIRender* sActive;    // the open session (the timer finds it)

    GrIRender(GPURenderer* r) : rend(r), owner(NULL), mgr(NULL), bmp(NULL), scene(NULL), useViewNode(false),
        viewNode(NULL), vpt(NULL), prog(NULL), watch(NULL), dirty(false), refine(false), busy(false),
        restale(false), session(false), timer(0), doneAt(0), lastTM(1), lastFov(0.0f), lastPersp(TRUE), lastT(0), lastSum(0) {}
    ~GrIRender() { EndSession(); }

    void BeginSession()
    {
        if (session) return;
        session = true;
        sActive = this;
        watch = new GrSceneWatch(&dirty, &restale, &busy);
        GeomCacheClear();
        restale = true; dirty = true;
        RegisterNotification(NodesChanged, this, NOTIFY_SCENE_ADDED_NODE);
        RegisterNotification(NodesChanged, this, NOTIFY_SCENE_POST_DELETED_NODE);
        RegisterNotification(NodesChanged, this, NOTIFY_FILE_POST_OPEN);
        RegisterNotification(NodesChanged, this, NOTIFY_SYSTEM_POST_RESET);
        RegisterNotification(NodesChanged, this, NOTIFY_SCENE_UNDO);
        RegisterNotification(NodesChanged, this, NOTIFY_SCENE_REDO);
        GetCOREInterface()->RegisterRedrawViewsCallback(this);
        timer = SetTimer(NULL, 0, 100, TimerProc);
    }
    void EndSession()
    {
        if (!session) return;
        session = false;
        if (timer) KillTimer(NULL, timer);
        timer = 0;
        GetCOREInterface()->UnRegisterRedrawViewsCallback(this);
        UnRegisterNotification(NodesChanged, this, NOTIFY_SCENE_ADDED_NODE);
        UnRegisterNotification(NodesChanged, this, NOTIFY_SCENE_POST_DELETED_NODE);
        UnRegisterNotification(NodesChanged, this, NOTIFY_FILE_POST_OPEN);
        UnRegisterNotification(NodesChanged, this, NOTIFY_SYSTEM_POST_RESET);
        UnRegisterNotification(NodesChanged, this, NOTIFY_SCENE_UNDO);
        UnRegisterNotification(NodesChanged, this, NOTIFY_SCENE_REDO);
        delete watch;
        watch = NULL;
        RtBvhCacheClear();
        GeomCacheClear();
        rend->kept = RtSceneData(); rend->keptValid = false;
        if (sActive == this) sActive = NULL;
    }
    static void NodesChanged(void* param, NotifyInfo*)
    {
        GrIRender* ir = static_cast<GrIRender*>(param);
        if (!ir->dirty) GrIrNote(_T("change: objects added or deleted"));
        ir->restale = true; ir->dirty = true;
        gGeomDirtyAll = true;
    }
    static void CALLBACK TimerProc(HWND, UINT, UINT_PTR, DWORD)
    {
        if (sActive) sActive->Tick();
    }
    // Viewport redraws: the view or the time may have changed.
    void proc(Interface* ip)
    {
        if (busy || !session) return;
        TimeValue t = ip->GetTime();
        // Time: objects whose shape is animated are read again (the cache
        // checks each object's validity); transforms are always read.
        if (t != lastT) { lastT = t; dirty = true; GrIrNote(_T("change: time")); }
        if (useViewNode || !vpt) return;
        Matrix3 tm; vpt->GetAffineTM(tm);
        BOOL persp = vpt->IsPerspView();
        float fov = vpt->GetFOV();
        if (!(tm == lastTM) || persp != lastPersp || fov != lastFov) { lastTM = tm; lastPersp = persp; lastFov = fov; dirty = true; GrIrNote(_T("change: view")); }
    }
    // What sends no message: objects hidden (also by layer or category), the
    // background and ambient colours, another environment map.
    size_t StateSum()
    {
        Interface* ip = GetCOREInterface();
        Interval iv = FOREVER;
        TimeValue t = ip->GetTime();
        Point3 c[2]; c[0] = ip->GetBackGround(t, iv); c[1] = ip->GetAmbient(t, iv);
        size_t h = ip->GetUseEnvironmentMap() ? (size_t)ip->GetEnvironmentMap() : 0;
        for (int i = 0; i < 6; i++) h = h * 31 + (size_t)(c[i / 3][i % 3] * 65535.0f);
        for (size_t i = 0; watch && i < watch->nodes.size(); i++)
        {
            RefTargetHandle r = watch->nodes[i];
            if (r && r->SuperClassID() == BASENODE_CLASS_ID) h = h * 31 + (static_cast<INode*>(r)->IsNodeHidden(TRUE) ? 2 : 1);
        }
        return h;
    }
    void Tick()
    {
        if (busy || !session || !bmp || !scene) return;
        if (restale && watch) { busy = true; watch->Watch(scene); busy = false; restale = false; }
        size_t sum = StateSum();
        if (sum != lastSum) { lastSum = sum; dirty = true; GrIrNote(_T("change: hidden objects or environment")); }
        if (dirty) { dirty = false; DoRender(true); refine = true; }
        // The full pass waits half a second, so the quick pass is shown and
        // Max takes input first (another change means another quick pass).
        else if (refine && GetTickCount() - doneAt > 500) { refine = false; DoRender(false); }
    }
    void DoRender(bool quick)
    {
        busy = true;
        Interface* ip = GetCOREInterface();
        TimeValue t = ip->GetTime();
        lastT = t;
        RendParams rp;
        rp.rendType = RENDTYPE_NORMAL;
        rp.width = bmp->Width(); rp.height = bmp->Height();
        rp.frameDur = GetTicksPerFrame();
        rp.envMap = ip->GetUseEnvironmentMap() ? ip->GetEnvironmentMap() : NULL;
        ToneOperatorInterface* toi = static_cast<ToneOperatorInterface*>(GetCOREInterface(TONE_OPERATOR_INTERFACE));
        rp.pToneOp = toi ? toi->GetToneOperator() : NULL;
        FrameRendParams frp;
        Interval iv = FOREVER;
        Point3 amb = ip->GetAmbient(t, iv), bg = ip->GetBackGround(t, iv);
        frp.ambient = Color(amb.x, amb.y, amb.z);
        frp.background = Color(bg.x, bg.y, bg.z);
        frp.regxmin = 0; frp.regymin = 0; frp.regxmax = rp.width - 1; frp.regymax = rp.height - 1;
        frp.blowupCenter = Point2(0.5f, 0.5f); frp.blowupFactor = Point2(1.0f, 1.0f);
        INode* vnode = useViewNode ? viewNode : NULL;
        ViewParams vp;
        bool haveVp = false;
        if (!vnode && vpt)
        {
            vpt->GetAffineTM(vp.affineTM);
            vp.prevAffineTM = vp.affineTM;
            vp.hither = 0.0f; vp.yon = 1e30f; vp.distance = 1.0f;
            vp.nearRange = 0.0f; vp.farRange = 1e30f;
            vp.fov = vpt->GetFOV();
            if (vpt->IsPerspView()) { vp.projType = PROJ_PERSPECTIVE; vp.zoom = 1.0f; }
            else
            {
                // Parallel: the viewport's width in world units, from its
                // left and right edges (GetVPWorldWidth isn't that).
                GraphicsWindow* gw = vpt->getGW();
                int w = gw ? gw->getWinSizeX() : 400, h = gw ? gw->getWinSizeY() : 300;
                IPoint2 a(0, h / 2), b(w, h / 2);
                float ww = Length(vpt->MapScreenToView(b, -1.0f) - vpt->MapScreenToView(a, -1.0f));
                vp.projType = PROJ_PARALLEL;
                vp.zoom = (ww > 0.0f ? ww : 400.0f) / 400.0f;    // Max's VIEW_DEFAULT_WIDTH
            }
            lastTM = vp.affineTM; lastPersp = vpt->IsPerspView(); lastFov = vp.fov;
            haveVp = true;
        }
        // Quick pass: the panel's settings, cut down.
        int aa = rend->aaGrid, paths = rend->giPaths, ls = rend->lightSamples;
        float noise = rend->noiseThresh; BOOL dn = rend->denoise;
        if (quick) { rend->aaGrid = 1; rend->giPaths = 1; rend->lightSamples = 1; rend->noiseThresh = 0.0f; rend->denoise = TRUE; }
        rend->sceneNode = scene;
        rend->viewNode = vnode;
        rend->RP = rp;
        rend->defLights = defl;
        rend->history = TemporalHistory();
        if (haveVp) rend->viewParams = vp;
        rend->keepExport = true;
        rend->reuseExport = !quick;      // the full pass follows a quick pass of the same scene
        if (prog) prog->SetIRenderTitle(quick ? _T("GPU Render ActiveShade (quick)") : _T("GPU Render ActiveShade"));
        // No progress callback: ActiveShade's own one swallows the keys and
        // clicks made while rendering (they reach Max afterwards instead).
        DWORD t0 = GetTickCount();
        GrIrNote(_T("%s pass: start (%d x %d)"), quick ? _T("quick") : _T("full"), rp.width, rp.height);
        // Max's notifications around the pass, as Scanline's ActiveShade sends them
        // (Hair and Fur builds its hairs then); changes they cause are ignored (busy).
        BroadcastNotification(NOTIFY_PRE_RENDER, (void*)&rp);
        // Render settings (TurboSmooth's render iterations, ...) when shapes are read
        // again; for a move, a light or the view the kept meshes are used.
        const bool shapes = quick && (gGeomDirtyAll || !gGeomDirty.empty());
        if (shapes) GrRenderState(scene, t, true);
        rend->Render(t, bmp, frp, owner, NULL, haveVp ? &vp : NULL);
        if (shapes) GrRenderState(scene, t, false);
        BroadcastNotification(NOTIFY_POST_RENDER);
        GrIrNote(_T("%s pass: rendered in %u ms (export %u, trace %u)"), quick ? _T("quick") : _T("full"),
                 GetTickCount() - t0, rend->lastExportMs, rend->lastTraceMs);
        if (quick)
        {
            // Keep the quick pass's log (the full pass overwrites gpurender_log.txt).
            TCHAR a[MAX_PATH], b[MAX_PATH];
            DWORD n = GetTempPath(MAX_PATH, a);
            if (n > 0 && n < MAX_PATH - 40)
            {
                _tcscpy(b, a);
                _tcscat(a, _T("gpurender_log.txt"));
                _tcscat(b, _T("gpurender_log_activeshade_quick.txt"));
                CopyFile(a, b, FALSE);
            }
        }
        rend->aaGrid = aa; rend->giPaths = paths; rend->lightSamples = ls; rend->noiseThresh = noise; rend->denoise = dn;
        rend->history = TemporalHistory();
        rend->keepExport = rend->reuseExport = false;
        if (!quick) { rend->kept = RtSceneData(); rend->keptValid = false; }   // free it
        if (mgr)
        {
            mgr->UpdateDisplay();
            if (mgr->GetHWnd()) UpdateWindow(mgr->GetHWnd());
        }
        doneAt = GetTickCount();
        GrIrNote(_T("  shown (%u ms after the start)"), doneAt - t0);
        busy = false;
    }

    void SetOwnerWnd(HWND h) { owner = h; }
    HWND GetOwnerWnd() const { return owner; }
    void SetIIRenderMgr(IIRenderMgr* m) { mgr = m; }
    IIRenderMgr* GetIIRenderMgr(IIRenderMgr*) const { return mgr; }
    void SetBitmap(Bitmap* b) { bmp = b; dirty = true; }
    Bitmap* GetBitmap(Bitmap*) const { return bmp; }
    void SetSceneINode(INode* n) { scene = n; restale = true; dirty = true; }
    INode* GetSceneINode() const { return scene; }
    void SetUseViewINode(bool b) { useViewNode = b; dirty = true; }
    bool GetUseViewINode() const { return useViewNode; }
    void SetViewINode(INode* n) { viewNode = n; dirty = true; }
    INode* GetViewINode() const { return viewNode; }
    void SetViewExp(ViewExp* v) { vpt = v; dirty = true; }
    ViewExp* GetViewExp() const { return vpt; }
    void SetRegion(const Box2& r) { region = r; }
    const Box2& GetRegion() const { return region; }
    void SetDefaultLights(DefaultLight* l, int n) { defl.assign(l, l + (l ? n : 0)); }
    const DefaultLight* GetDefaultLights(int& n) const { n = (int)defl.size(); return defl.empty() ? NULL : &defl[0]; }
    void SetProgressCallback(IRenderProgressCallback* p) { prog = p; }
    const IRenderProgressCallback* GetProgressCallback() const { return prog; }
    // Max's render button: render now (quick, then the full pass).
    void Render(Bitmap* b)
    {
        if (b) bmp = b;
        if (busy || !bmp || !scene) { dirty = true; return; }
        if (restale && watch) { busy = true; watch->Watch(scene); busy = false; restale = false; }
        dirty = false;
        DoRender(true);
        refine = true;
    }
    ULONG GetNodeHandle(int, int) { return 0; }
    bool GetScreenBBox(Box2&, INode*) { return false; }
    ActionTableId GetActionTableId() { return 0; }
    ActionCallback* GetActionCallback() { return NULL; }
    // Only while a pass runs: a pending update must not block a normal
    // render (Max refuses it as "possible recursion").
    BOOL IsRendering() { return busy; }
};
GrIRender* GrIRender::sActive = NULL;

void* GrIRenderInterface(GPURenderer* r, GrIRender*& ir)
{
    if (!ir) ir = new GrIRender(r);
    return static_cast<IInteractiveRender*>(ir);
}
void GrIRenderDelete(GrIRender* ir) { delete ir; }
