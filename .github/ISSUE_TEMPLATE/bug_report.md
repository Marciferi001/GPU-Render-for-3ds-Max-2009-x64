---
name: Bug report
about: Something renders wrong, crashes or is slow
labels: bug
---

**What happened**
A short description, and what you expected instead.

**How to reproduce**
1.
2.

**Device report**
In Max's MAXScript Listener run `GPURender.deviceReport()` and paste its text here (it is also
saved as `%TEMP%\gpurender_report.txt`). Without Max, run `grtest.exe --report` from GPU Render's
plugins folder in a command window. It lists Windows, the driver, your GPUs, the back end each one
uses, and a short benchmark on each GPU.

```
(paste the report here)
```

**Setup**
- 3ds Max version:
- GPU Render version / commit:

**Log**
Attach `gpurender_log.txt` (in your temp folder, `%TEMP%`) from the failing render.

**Scene file (optional, for GPU problems)**
Run `GPURender.saveScene @"C:\temp\bug.grs"` in the Listener, render once, and attach `bug.grs`
(zipped). It holds the exported scene, so the render can be repeated without Max or your .max file.

**Images / scene**
A screenshot of the result, and if possible a small .max scene that shows the problem.
