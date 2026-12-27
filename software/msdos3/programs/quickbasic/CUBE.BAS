' Smart IO rotating cube. Press any key to return to text mode.
' QB.COM loads QB.QLB for INTERRUPTX. Open CUBE.BAS and press F5.
'$INCLUDE: 'QB.BI'
DEFINT A-Z
DIM r AS RegTypeX, result AS RegTypeX
DIM row(0 TO 111) AS STRING * 112
DIM lastRow(0 TO 18) AS STRING * 56
DIM paletteBytes AS STRING * 12
DIM px(7), py(7), sine(31), mask(2)
f5Key$ = CHR$(0) + CHR$(&H3F)
mask(0) = 1: mask(1) = 2: mask(2) = 4
' Sine scaled by 64. Cosine is a quarter turn ahead.
DATA 0,12,24,36,45,53,59,63,64,63,59,53,45,36,24,12
FOR i = 0 TO 15
    READ sine(i)
    sine(i + 16) = -sine(i)
NEXT i

' Prepare four RGB colors once, so a retry never reads past DATA.
DATA 1,3,9, 10,34,63, 63,39,9, 16,63,53
FOR i = 1 TO 12
    READ component
    MID$(paletteBytes, i, 1) = CHR$(component)
NEXT i

StartVideo:
r.ax = &H13
CALL INTERRUPTX(&H10, r, result)
IF result.flags AND 1 THEN
    failedAt$ = "mode 13h"
    GOTO RecoverVideo
END IF
r.ax = &H8000
r.ds = VARSEG(paletteBytes)
r.si = VARPTR(paletteBytes)
r.cx = 12
r.dx = &HFA00
CALL INTERRUPTX(&H10, r, result)
IF result.flags AND 1 THEN
    failedAt$ = "palette"
    GOTO RecoverVideo
END IF

Animate:
DO
    IF textMode THEN
        FOR lineNo = 0 TO 18
            row(lineNo) = SPACE$(56)
        NEXT lineNo
    ELSE
        FOR lineNo = 0 TO 111
            row(lineNo) = STRING$(112, 0)
        NEXT lineNo
    END IF
    s = sine(angle)
    c = sine((angle + 8) MOD 32)
    ' Each bit of the vertex number gives the sign of one coordinate.
    FOR i = 0 TO 7
        x = (i AND 1) * 48 - 24
        y = (i AND 2) * 24 - 24
        z = (i AND 4) * 12 - 24
        ' Rotate about Y, tilt about X, then project onto the screen.
        u = (x * c - z * s) \ 64
        v = (x * s + z * c) \ 64
        depth = 150 + (4 * v + 3 * y) \ 5
        px(i) = 56 + u * 150 \ depth
        py(i) = 56 + (4 * y - 3 * v) * 30 \ depth
        IF textMode THEN
            px(i) = px(i) \ 2
            py(i) = py(i) \ 6
        END IF
    NEXT i

    FOR i = 0 TO 7
        ' Join vertices that differ in exactly one bit, once per edge.
        FOR axis = 0 TO 2
            j = i XOR mask(axis)
            IF i < j THEN
                ink$ = CHR$(axis + 1)
                IF textMode THEN ink$ = MID$("#*+", axis + 1, 1)
                GOSUB DrawEdge
            END IF
        NEXT axis
    NEXT i

    IF textMode THEN
        ' Send only changed cells. Check for a stop between rows.
        FOR lineNo = 0 TO 18
            nextRow$ = LEFT$(row(lineNo), 56)
            IF nextRow$ <> lastRow(lineNo) THEN
                FOR col = 1 TO 56
                    cell$ = MID$(nextRow$, col, 1)
                    IF cell$ <> MID$(lastRow(lineNo), col, 1) THEN
                        LOCATE lineNo + 4, col + 12
                        PRINT cell$;
                    END IF
                NEXT col
                lastRow(lineNo) = nextRow$
            END IF
            k$ = INKEY$
            IF k$ <> "" AND k$ <> f5Key$ THEN GOTO StopCube
        NEXT lineNo
    ELSE
        ' Send the centered 112 x 112 window in horizontal bursts.
        r.cx = 112
        FOR lineNo = 0 TO 111
            r.ds = VARSEG(row(lineNo))
            r.si = VARPTR(row(lineNo))
            r.dx = ((lineNo + 44) * 320& + 104) - 32768
            r.dx = r.dx XOR &H8000
            CALL INTERRUPTX(&H10, r, result)
            IF result.flags AND 1 THEN
                failedAt$ = "row" + STR$(lineNo)
                GOTO RecoverVideo
            END IF
        NEXT lineNo
        failures = 0
    END IF
    angle = (angle + 1) MOD 32
    k$ = INKEY$
    ' An extra F5 from starting the program must not stop it.
LOOP WHILE k$ = "" OR k$ = f5Key$
StopCube:
r.ax = 3
CALL INTERRUPTX(&H10, r, result)
END

RecoverVideo:
' BIOS keyboard polls reopen Smart IO after a lost transfer.
' Re-entering mode 13h clears the palette, so restore it too.
FOR poll = 1 TO 32
    k$ = INKEY$
NEXT poll
failures = failures + 1
IF failures < 4 THEN GOTO StartVideo
textMode = -1
FOR lineNo = 0 TO 18
    lastRow(lineNo) = SPACE$(56)
NEXT lineNo
CLS
PRINT "Cube in text mode. Smart IO failed at "; failedAt$
PRINT "Press any key to stop."
GOTO Animate

DrawEdge:
' Bresenham's algorithm uses only integer arithmetic.
x = px(i)
y = py(i)
dx = ABS(px(j) - x)
dy = ABS(py(j) - y)
sx = SGN(px(j) - x)
sy = SGN(py(j) - y)
balance = dx - dy
DO
    MID$(row(y), x + 1, 1) = ink$
    IF x = px(j) AND y = py(j) THEN EXIT DO
    twice = 2 * balance
    IF twice > -dy THEN
        balance = balance - dy
        x = x + sx
    END IF
    IF twice < dx THEN
        balance = balance + dx
        y = y + sy
    END IF
LOOP
RETURN
