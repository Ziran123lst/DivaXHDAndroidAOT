# HLE 契约差集报告

- 目标导入总数: **646**
- NID 命中参考契约: **359** (55.6%) —— ⚠️ 其中仅 123 个真有 HLE 代码，其余为契约记录
- 需新实现    : **287** (44.4%)

| 库 | 导入数 | 可复用 | 需新实现 | 复用率 |
|---|---:|---:|---:|---:|
| libc | 139 | 112 | 27 | 81% |
| libSceGnmDriver | 106 | 94 | 12 | 89% |
| libkernel | 60 | 28 | 32 | 47% |
| libSceFios2 | 35 | 22 | 13 | 63% |
| libScePosix | 26 | 3 | 23 | 12% |
| libSceNpTus | 23 | 0 | 23 | 0% |
| libSceHmd | 21 | 0 | 21 | 0% |
| libSceVideoOut | 16 | 7 | 9 | 44% |
| libSceAudio3d | 13 | 0 | 13 | 0% |
| libSceNpManager | 13 | 5 | 8 | 38% |
| libSceVrTracker | 12 | 0 | 12 | 0% |
| libSceNgs2 | 11 | 7 | 4 | 64% |
| libSceCamera | 10 | 0 | 10 | 0% |
| libScePlayGo | 10 | 0 | 10 | 0% |
| libSceSaveData | 10 | 8 | 2 | 80% |
| libSceVideodec2 | 10 | 0 | 10 | 0% |
| libSceUsbStorage | 9 | 0 | 9 | 0% |
| libSceRtc | 8 | 5 | 3 | 62% |
| libSceNpTrophy | 7 | 7 | 0 | 100% |
| libSceHmdSetupDialog | 6 | 0 | 6 | 0% |
| libScePad | 6 | 6 | 0 | 100% |
| libSceAppContent | 5 | 5 | 0 | 100% |
| libSceContentExport | 5 | 5 | 0 | 100% |
| libSceContentSearch | 5 | 5 | 0 | 100% |
| libSceImeDialog | 5 | 5 | 0 | 100% |
| libSceJpegDec | 5 | 5 | 0 | 100% |
| libSceMove | 5 | 0 | 5 | 0% |
| libSceMsgDialog | 5 | 5 | 0 | 100% |
| libScePngDec | 5 | 0 | 5 | 0% |
| libSceSaveDataDialog | 5 | 5 | 0 | 100% |
| libSceIme | 4 | 1 | 3 | 25% |
| libSceJpegEnc | 4 | 4 | 0 | 100% |
| libSceMouse | 4 | 1 | 3 | 25% |
| libSceNetCtl | 4 | 0 | 4 | 0% |
| libScePngEnc | 4 | 0 | 4 | 0% |
| libSceScreenShot | 4 | 4 | 0 | 100% |
| libSceSigninDialog | 4 | 0 | 4 | 0% |
| libSceSystemService | 4 | 3 | 1 | 75% |
| libSceUserService | 4 | 3 | 1 | 75% |
| libSceAudioIn | 3 | 0 | 3 | 0% |
| libSceNet | 3 | 0 | 3 | 0% |
| libSceSysmodule | 3 | 3 | 0 | 100% |
| libSceHttp | 2 | 0 | 2 | 0% |
| libSceSsl | 2 | 0 | 2 | 0% |
| libSceCommonDialog | 1 | 1 | 0 | 100% |

## 需新实现的函数（按库分组）

### libkernel  (32)
- `3PtV6p3QNX4` 3PtV6p3QNX4#t#I
- `vNe1w4diLCs` vNe1w4diLCs#t#I
- `UK2Tl2DWUns` UK2Tl2DWUns#t#I
- `kBwCPsYX-m4` kBwCPsYX-m4#t#I
- `j2AIqSqJP0w` j2AIqSqJP0w#t#I
- `1G3lF1Gg1k8` 1G3lF1Gg1k8#t#I
- `eV9wAD2riIA` eV9wAD2riIA#t#I
- `188x57JYp0g` 188x57JYp0g#t#I
- `R1Jvn8bSCW8` R1Jvn8bSCW8#t#I
- `4czppHBiriw` 4czppHBiriw#t#I
- `Zxa0VhQVTsk` Zxa0VhQVTsk#t#I
- `fgxnMeTNUtY` fgxnMeTNUtY#t#I
- `wzvqT4UqKX8` wzvqT4UqKX8#t#I
- `QKd0qM58Qes` QKd0qM58Qes#t#I
- `-Wreprtu0Qs` -Wreprtu0Qs#t#I
- `El+cQ20DynU` El+cQ20DynU#t#I
- `eXbUSpEaTsA` eXbUSpEaTsA#t#I
- `DzES9hQF4f4` DzES9hQF4f4#t#I
- `4+h9EzwKF4I` 4+h9EzwKF4I#t#I
- `BpFoboUJoZU` BpFoboUJoZU#t#I
- `8mql9OcQnd4` 8mql9OcQnd4#t#I
- `IOnSvHzqu6A` IOnSvHzqu6A#t#I
- `JTvBflhYazQ` JTvBflhYazQ#t#I
- `smWEktiyyG0` smWEktiyyG0#t#I
- `F8bUHwAG284` F8bUHwAG284#t#I
- `jpFjmgAC5AE` jpFjmgAC5AE#t#I
- `g+PZd2hiacg` g+PZd2hiacg#t#I
- `kDh-NfxgMtE` kDh-NfxgMtE#t#I
- `3kg7rT0NQIs` 3kg7rT0NQIs#t#I
- `oib76F-12fk` oib76F-12fk#t#I
- `Cg4srZ6TKbU` Cg4srZ6TKbU#t#I
- `4wSze92BhLI` 4wSze92BhLI#t#I

### libc  (27)
- `EH-x713A99c` EH-x713A99c#u#u
- `DuW5ZqZv-70` DuW5ZqZv-70#u#u
- `ob5xAW4ln-0` ob5xAW4ln-0#u#u
- `tcVi5SivF7Q` tcVi5SivF7Q#u#u
- `c41UEHVtiEA` c41UEHVtiEA#u#u
- `VUzjXknPPBs` VUzjXknPPBs#u#u
- `9yDWMxEFdJU` 9yDWMxEFdJU#u#u
- `CkY0AVa-frg` CkY0AVa-frg#u#u
- `-QgqOT5u2Vk` -QgqOT5u2Vk#u#u
- `zvl6nrvd0sE` zvl6nrvd0sE#u#u
- `b-xTWRgI1qw` b-xTWRgI1qw#u#u
- `6ei1eQn2WIc` 6ei1eQn2WIc#u#u
- `mnufPlYbnN0` mnufPlYbnN0#u#u
- `pDFe-IgbTPg` pDFe-IgbTPg#u#u
- `u0XOsuOmOzc` u0XOsuOmOzc#u#u
- `nlaojL9hDtA` nlaojL9hDtA#u#u
- `m5wN+SwZOR4` m5wN+SwZOR4#u#u
- `q0F6yS-rCms` q0F6yS-rCms#u#u
- `kHg45qPC6f0` kHg45qPC6f0#u#u
- `kDZvoVssCgQ` kDZvoVssCgQ#u#u
- `-kU6bB4M-+k` -kU6bB4M-+k#u#u
- `oVkZ8W8-Q8A` oVkZ8W8-Q8A#u#u
- `dnaeGXbjP6E` dnaeGXbjP6E#u#u
- `fiOgmWkP+Xc` fiOgmWkP+Xc#u#u
- `Lyx2DzUL7Lc` Lyx2DzUL7Lc#u#u
- `iU0z6SdUNbI` iU0z6SdUNbI#u#u
- `uVRcM2yFdP4` uVRcM2yFdP4#u#u

### libSceNpTus  (23)
- `-SUR+UoLS6c` -SUR+UoLS6c#h#i
- `2eq1bMwgZYo` 2eq1bMwgZYo#h#i
- `BIkMmUfNKWM` BIkMmUfNKWM#h#i
- `H3uq7x0sZOI` H3uq7x0sZOI#h#i
- `cRVmNrJDbG8` cRVmNrJDbG8#h#i
- `ukr6FBSrkJw` ukr6FBSrkJw#h#i
- `0DT5bP6YzBo` 0DT5bP6YzBo#h#i
- `xutwCvsydkk` xutwCvsydkk#h#i
- `mYhbiRtkE1Y` mYhbiRtkE1Y#h#i
- `o02Mtf8G6V0` o02Mtf8G6V0#h#i
- `XOzszO4ONWU` XOzszO4ONWU#h#i
- `GQHCksS7aLs` GQHCksS7aLs#h#i
- `pgcNwFHoOL4` pgcNwFHoOL4#h#i
- `NGCeFUl5ckM` NGCeFUl5ckM#h#i
- `F+eQlfcka98` F+eQlfcka98#h#i
- `uFxVYJEkcmc` uFxVYJEkcmc#h#i
- `4NrufkNCkiE` 4NrufkNCkiE#h#i
- `+RhzSuuXwxo` +RhzSuuXwxo#h#i
- `c6aYoa47YgI` c6aYoa47YgI#h#i
- `1Cz0hTJFyh4` 1Cz0hTJFyh4#h#i
- `ukC55HsotJ4` ukC55HsotJ4#h#i
- `3bh2aBvvmvM` 3bh2aBvvmvM#h#i
- `CcIH40dYS88` CcIH40dYS88#h#i

### libScePosix  (23)
- `wuCroIGjt2g` wuCroIGjt2g#H#I
- `UqDGjXA5yUM` UqDGjXA5yUM#H#I
- `mkx2fVhNMsg` mkx2fVhNMsg#H#I
- `RXXqi4CtF8w` RXXqi4CtF8w#H#I
- `2MOy+rUfuhQ` 2MOy+rUfuhQ#H#I
- `27bAgiJmOh0` 27bAgiJmOh0#H#I
- `Op8TBGY5KHg` Op8TBGY5KHg#H#I
- `ltCfaGr2JGE` ltCfaGr2JGE#H#I
- `7H0iTOciTLo` 7H0iTOciTLo#H#I
- `K-jXhbt2gn4` K-jXhbt2gn4#H#I
- `2Z+PpY6CaJg` 2Z+PpY6CaJg#H#I
- `yS8U2TGCe1A` yS8U2TGCe1A#H#I
- `zHchY8ft5pk` zHchY8ft5pk#H#I
- `wtkt-teR1so` wtkt-teR1so#H#I
- `JKyG3SWyA10` JKyG3SWyA10#H#I
- `euKRgm0Vn2M` euKRgm0Vn2M#H#I
- `2Q0z6rnBrTE` 2Q0z6rnBrTE#H#I
- `OxhIB8LB-PQ` OxhIB8LB-PQ#H#I
- `+U1R4WtXvoc` +U1R4WtXvoc#H#I
- `7Xl257M4VNI` 7Xl257M4VNI#H#I
- `h9CcP3J0oVM` h9CcP3J0oVM#H#I
- `EotR8a3ASf4` EotR8a3ASf4#H#I
- `B5GmVDKwpn0` B5GmVDKwpn0#H#I

### libSceHmd  (21)
- `6biw1XHTSqQ` 6biw1XHTSqQ#Q#R
- `BWY-qKM5hxE` BWY-qKM5hxE#Q#R
- `thDt9upZlp8` thDt9upZlp8#Q#R
- `NPQwYFqi0bs` NPQwYFqi0bs#Q#R
- `s-J66ar9g50` s-J66ar9g50#Q#R
- `d2g5Ij7EUzo` d2g5Ij7EUzo#Q#R
- `ZrV5YIqD09I` ZrV5YIqD09I#Q#R
- `OuygGEWkins` OuygGEWkins#Q#R
- `TkcANcGM0s8` TkcANcGM0s8#Q#R
- `z0KtN1vqF2E` z0KtN1vqF2E#Q#R
- `IWybWbR-xvA` IWybWbR-xvA#Q#R
- `kLUAkN6a1e8` kLUAkN6a1e8#Q#R
- `E+dPfjeQLHI` E+dPfjeQLHI#Q#R
- `LjdLRysHU6Y` LjdLRysHU6Y#Q#R
- `vzMEkwBQciM` vzMEkwBQciM#Q#R
- `iGNNpDDjcwo` iGNNpDDjcwo#Q#R
- `z-RMILqP6tE` z-RMILqP6tE#Q#R
- `dntZTJ7meIU` dntZTJ7meIU#Q#R
- `3JyuejcNhC0` 3JyuejcNhC0#Q#R
- `mKa8scOc4-k` mKa8scOc4-k#Q#R
- `kcldQ7zLYQQ` kcldQ7zLYQQ#Q#R

### libSceAudio3d  (13)
- `jO2tec4dJ2M` jO2tec4dJ2M#M#N
- `4uyHN9q4ZeU` 4uyHN9q4ZeU#M#N
- `1HXxo-+1qCw` 1HXxo-+1qCw#M#N
- `pZlOm1aF3aA` pZlOm1aF3aA#M#N
- `ucEsi62soTo` ucEsi62soTo#M#N
- `7NYEzJ9SJbM` 7NYEzJ9SJbM#M#N
- `9tEwE0GV0qo` 9tEwE0GV0qo#M#N
- `UmCvjSmuZIw` UmCvjSmuZIw#M#N
- `lw0qrdSjZt8` lw0qrdSjZt8#M#N
- `OyVqOeVNtSk` OyVqOeVNtSk#M#N
- `XeDDK0xJWQA` XeDDK0xJWQA#M#N
- `VEVhZ9qd4ZY` VEVhZ9qd4ZY#M#N
- `WW1TS2iz5yc` WW1TS2iz5yc#M#N

### libSceFios2  (13)
- `6jTNxzXckKU` 6jTNxzXckKU#C#D
- `YlKCkfJL+Y8` YlKCkfJL+Y8#C#D
- `X+7rIfY97Ps` X+7rIfY97Ps#C#D
- `bfgo2Otmqz0` bfgo2Otmqz0#C#D
- `q8CfetImdIY` q8CfetImdIY#C#D
- `FdjoqFQOlt0` FdjoqFQOlt0#C#D
- `w13Ojm7ON9o` w13Ojm7ON9o#C#D
- `n5TUlwdhGSA` n5TUlwdhGSA#C#D
- `vtHd00f0O50` vtHd00f0O50#C#D
- `bDupEgbQ6Fk` bDupEgbQ6Fk#C#D
- `OY8v8WDzn3s` OY8v8WDzn3s#C#D
- `2wvqS7Odb6M` 2wvqS7Odb6M#C#D
- `U6Qhv-QWXTc` U6Qhv-QWXTc#C#D

### libSceGnmDriver  (12)
- `5q95ravnueg` 5q95ravnueg#E#F
- `f5QQLp9rzGk` f5QQLp9rzGk#E#F
- `8lH54sfjfmU` 8lH54sfjfmU#E#F
- `SXw4dZEkgpA` SXw4dZEkgpA#E#F
- `qGP74T5OWJc` qGP74T5OWJc#E#F
- `hsZPf1lON7E` hsZPf1lON7E#E#F
- `RX7XCNSaL6I` RX7XCNSaL6I#E#F
- `5SHGNwLXBV4` 5SHGNwLXBV4#E#F
- `HzMN7ANqYEc` HzMN7ANqYEc#E#F
- `rTIV11nMQuM` rTIV11nMQuM#E#F
- `MBMa6EFu4Ko` MBMa6EFu4Ko#E#F
- `Q7t4VEYLafI` Q7t4VEYLafI#E#F

### libSceVrTracker  (12)
- `zvyKP0Z3UvU` zvyKP0Z3UvU#T#U
- `76OBvrrQXUc` 76OBvrrQXUc#T#U
- `XoeWzXlrnMw` XoeWzXlrnMw#T#U
- `TVegDMLaBB8` TVegDMLaBB8#T#U
- `ARhgpXvwoR0` ARhgpXvwoR0#T#U
- `QkRl7pART9M` QkRl7pART9M#T#U
- `K7yhYrsIBPc` K7yhYrsIBPc#T#U
- `EUCaQtXXYNI` EUCaQtXXYNI#T#U
- `sIh8GwcevaQ` sIh8GwcevaQ#T#U
- `qBjnR0HtMYI` qBjnR0HtMYI#T#U
- `IBv4P3q1pQ0` IBv4P3q1pQ0#T#U
- `Q8skQqEwn5c` Q8skQqEwn5c#T#U

### libSceCamera  (10)
- `p6n3Npi3YY4` p6n3Npi3YY4#B#C
- `OMS9LlcrvBo` OMS9LlcrvBo#B#C
- `WZpxnSAM-ds` WZpxnSAM-ds#B#C
- `mxgMmR+1Kr0` mxgMmR+1Kr0#B#C
- `U3BVwQl2R5Q` U3BVwQl2R5Q#B#C
- `BHn83xrF92E` BHn83xrF92E#B#C
- `VQ+5kAqsE2Q` VQ+5kAqsE2Q#B#C
- `9EpRYMy7rHU` 9EpRYMy7rHU#B#C
- `2G2C0nmd++M` 2G2C0nmd++M#B#C
- `wpeyFwJ+UEI` wpeyFwJ+UEI#B#C

### libScePlayGo  (10)
- `Uco1I0dlDi8` Uco1I0dlDi8#N#O
- `v6EZ-YWRdMs` v6EZ-YWRdMs#N#O
- `uWIYLFkkwqk` uWIYLFkkwqk#N#O
- `-RJWNMK3fC8` -RJWNMK3fC8#N#O
- `Nn7zKwnA5q0` Nn7zKwnA5q0#N#O
- `ts6GlZOKRrE` ts6GlZOKRrE#N#O
- `M1Gma1ocrGE` M1Gma1ocrGE#N#O
- `-Q1-u1a7p0g` -Q1-u1a7p0g#N#O
- `4AAcTU9R3XM` 4AAcTU9R3XM#N#O
- `MPe0EeBGM-E` MPe0EeBGM-E#N#O

### libSceVideodec2  (10)
- `eD+X2SmxUt4` eD+X2SmxUt4#L#M
- `CNNRoRYd8XI` CNNRoRYd8XI#L#M
- `852F5+q6+iM` 852F5+q6+iM#L#M
- `jwImxXRGSKA` jwImxXRGSKA#L#M
- `l1hXwscLuCY` l1hXwscLuCY#L#M
- `NtXRa3dRzU0` NtXRa3dRzU0#L#M
- `RnDibcGCPKw` RnDibcGCPKw#L#M
- `qqMCwlULR+E` qqMCwlULR+E#L#M
- `UvtA3FAiF4Y` UvtA3FAiF4Y#L#M
- `wJXikG6QFN8` wJXikG6QFN8#L#M

### libSceUsbStorage  (9)
- `BDDZwF5kuTc` BDDZwF5kuTc#o#p
- `Wp8zHTocS5E` Wp8zHTocS5E#o#p
- `-GvBqz54ssU` -GvBqz54ssU#o#p
- `mryrNITeYvI` mryrNITeYvI#o#p
- `tO8DvyElInw` tO8DvyElInw#o#p
- `vFkdkzJgSpw` vFkdkzJgSpw#o#p
- `IDYJZSeBgDs` IDYJZSeBgDs#o#p
- `fl3roYs7F9U` fl3roYs7F9U#o#p
- `+Ib-MHNUf80` +Ib-MHNUf80#o#p

### libSceVideoOut  (9)
- `Xru92wHJRmg` Xru92wHJRmg#K#L
- `uquVH4-Du78` uquVH4-Du78#K#L
- `N1bEoJ4SRw4` N1bEoJ4SRw4#K#L
- `oNOQn3knW6s` oNOQn3knW6s#K#L
- `6kPnj51T62Y` 6kPnj51T62Y#K#L
- `zgXifHT9ErY` zgXifHT9ErY#K#L
- `pjkDsgxli6c` pjkDsgxli6c#K#L
- `U46NwOiJpys` U46NwOiJpys#K#L
- `N5KDtkIjjJ4` N5KDtkIjjJ4#K#L

### libSceNpManager  (8)
- `2rsFmlGWleQ` 2rsFmlGWleQ#e#f
- `GpLQDNKICac` GpLQDNKICac#e#f
- `p-o74CnoNzY` p-o74CnoNzY#e#f
- `XDncXQIJUSk` XDncXQIJUSk#e#f
- `ilwLM4zOmu4` ilwLM4zOmu4#e#f
- `GFhVUpRmbHE` GFhVUpRmbHE#e#f
- `bMG3cVmUmuk` bMG3cVmUmuk#e#f
- `jyi5p9XWUSs` jyi5p9XWUSs#e#f

### libSceHmdSetupDialog  (6)
- `nmHzU4Gh0xs` nmHzU4Gh0xs#q#r
- `6lVRHMV5LY0` 6lVRHMV5LY0#q#r
- `NB1Y2kA2jCY` NB1Y2kA2jCY#q#r
- `NNgiV4T+akU` NNgiV4T+akU#q#r
- `+z4OJmFreZc` +z4OJmFreZc#q#r
- `Ud7j3+RDIBg` Ud7j3+RDIBg#q#r

### libSceMove  (5)
- `IFQwtT2CeY0` IFQwtT2CeY0#R#S
- `j1ITE-EoJmE` j1ITE-EoJmE#R#S
- `HzC60MfjJxU` HzC60MfjJxU#R#S
- `ttU+JOhShl4` ttU+JOhShl4#R#S
- `f2bcpK6kJfg` f2bcpK6kJfg#R#S

### libScePngDec  (5)
- `m0uW+8pFyaw` m0uW+8pFyaw#V#W
- `WC216DD3El4` WC216DD3El4#V#W
- `QbD+eENEwo8` QbD+eENEwo8#V#W
- `U6h4e5JRPaQ` U6h4e5JRPaQ#V#W
- `-6srIGbLTIU` -6srIGbLTIU#V#W

### libSceNetCtl  (4)
- `iQw3iQPhvUQ` iQw3iQPhvUQ#P#Q
- `uBPlr0lbuiI` uBPlr0lbuiI#P#Q
- `gky0+oaNM4k` gky0+oaNM4k#P#Q
- `Z4wwCFiBELQ` Z4wwCFiBELQ#P#Q

### libSceNgs2  (4)
- `hyVLT2VlOYk` hyVLT2VlOYk#F#G
- `U546k6orxQo` U546k6orxQo#F#G
- `M4LYATRhRUE` M4LYATRhRUE#F#G
- `mPYgU4oYpuY` mPYgU4oYpuY#F#G

### libScePngEnc  (4)
- `7aGTPfrqT9s` 7aGTPfrqT9s#X#Y
- `RUrWdwTWZy8` RUrWdwTWZy8#X#Y
- `xgDjJKpcyHo` xgDjJKpcyHo#X#Y
- `9030RnBDoh4` 9030RnBDoh4#X#Y

### libSceSigninDialog  (4)
- `mlYGfmqE3fQ` mlYGfmqE3fQ#r#s
- `JlpJVoRWv7U` JlpJVoRWv7U#r#s
- `LXlmS6PvJdU` LXlmS6PvJdU#r#s
- `Bw31liTFT3A` Bw31liTFT3A#r#s

### libSceAudioIn  (3)
- `Jh6WbHhnI68` Jh6WbHhnI68#s#t
- `LozEOU8+anM` LozEOU8+anM#s#t
- `5NE8Sjc7VC8` 5NE8Sjc7VC8#s#t

### libSceIme  (3)
- `VkqLPArfFdc` VkqLPArfFdc#Z#a
- `eaFXjfJv3xs` eaFXjfJv3xs#Z#a
- `-4GCfYdNF1s` -4GCfYdNF1s#Z#a

### libSceMouse  (3)
- `cAnT0Rw-IwU` cAnT0Rw-IwU#Y#Z
- `RaqxZIf6DvE` RaqxZIf6DvE#Y#Z
- `x8qnXqh-tiM` x8qnXqh-tiM#Y#Z

### libSceNet  (3)
- `dgJBaeJnGpo` dgJBaeJnGpo#O#P
- `K7RlrTkI-mw` K7RlrTkI-mw#O#P
- `cTGkc6-TBlI` cTGkc6-TBlI#O#P

### libSceRtc  (3)
- `M1TvFst-jrM` M1TvFst-jrM#I#J
- `8Yr143yEnRo` 8Yr143yEnRo#I#J
- `BtqmpTRXHgk` BtqmpTRXHgk#I#J

### libSceHttp  (2)
- `A9cVMUtEp4Y` A9cVMUtEp4Y#g#h
- `Ik-KpLTlf7Q` Ik-KpLTlf7Q#g#h

### libSceSaveData  (2)
- `S1GkePI17zQ` S1GkePI17zQ#b#c
- `85zul--eGXs` 85zul--eGXs#b#c

### libSceSsl  (2)
- `hdpVEUDFW3s` hdpVEUDFW3s#f#g
- `0K1yQ6Lv-Yc` 0K1yQ6Lv-Yc#f#g

### libSceSystemService  (1)
- `656LMQSrg6U` 656LMQSrg6U#S#T

### libSceUserService  (1)
- `yH17Q6NWtVg` yH17Q6NWtVg#D#E
