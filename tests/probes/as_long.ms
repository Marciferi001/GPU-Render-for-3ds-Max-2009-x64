-- ActiveShade under load: 300 changes, one a second (move, hide, show, material, add, delete),
-- memory every 50. First open ActiveShade on as_auto.ms's scene, then run this.
global ASLMax
if ASLMax == undefined do ASLMax = 300        -- (3600: an hour)
global ASLn = 0, ASLOut = GR_TESTS + @"output\as_long.txt", ASLRoll
(local f = createFile ASLOut; format "start: Max % MB\n" ((sysInfo.getMAXMemoryInfo())[3] / 1048576) to:f; close f)
rollout ASLRoll "ActiveShade load"
(
    timer tm interval:1000
    on tm tick do
    (
        try with undo off
        (
            local k = mod ASLn 6
            if k == 0 do $ASTeapot.pos.x = random -30 30
            if k == 1 do $ASNoise.isHidden = not $ASNoise.isHidden
            if k == 2 do $ASTeapot.material.diffuse = random black white
            if k == 3 do box name:"ASTemp" length:15 width:15 height:(random 10 60) pos:[random -60 60, -70, 0]
            if k == 4 do $ASLight.pos.x = random -150 150
            if k == 5 do delete $ASTemp*
        ) catch ( local f = openFile ASLOut mode:"a"; format "% error %\n" ASLn (getCurrentException()) to:f; close f )
        ASLn += 1
        if mod ASLn (if ASLMax > 300 then 300 else 50) == 0 do ( gc light:true; local f = openFile ASLOut mode:"a"; format "% changes: Max % MB\n" ASLn ((sysInfo.getMAXMemoryInfo())[3] / 1048576) to:f; close f )
        if ASLn >= ASLMax do ( tm.active = false; local f = openFile ASLOut mode:"a"; format "done\n" to:f; close f )
    )
)
createDialog ASLRoll 160 20 1150 700
