-- Fifth part of retest_300.ms: render effects, UV noise bump, delete without undo, list of old scenes.
(
    local out = createFile (GR_TESTS + @"output\retest_e.txt")
    format "%\n" (GPURender.listDevices()) to:out
    try ( fileIn (GR_TESTS + "probes\\retest_300c.ms") ) catch (format "300c: %\n" (getCurrentException()) to:out)
    fn walk d depth out =
    (
        for f in getFiles (d + "*.max") do format "MAX % | % | %\n" (getFileModDate f) (getFileSize f) f to:out
        if depth > 0 do for s in getDirectories (d + "*") do walk s (depth - 1) out
    )
    walk ((getDir #scene) + "\\") 3 out
    walk ("C:\\Users\\" + sysInfo.username + "\\Documents\\") 3 out
    walk ("C:\\Users\\" + sysInfo.username + "\\Desktop\\") 2 out
    close out
    format "retest_e: done\n"
)
