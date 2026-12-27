' Bubble sort. Each pass moves the largest remaining value to the right.
DEFINT A-Z
CONST n = 10
DIM a(1 TO n)
DATA 42, 7, -3, 19, 7, 0, 25, 1, 13, -8

CLS
LOCATE 2, 1
PRINT "Bubble sort"
PRINT "Before:";
FOR i = 1 TO n
    READ a(i)
    PRINT a(i);
NEXT i
PRINT

FOR last = n TO 2 STEP -1
    changed = 0
    FOR i = 1 TO last - 1
        IF a(i) > a(i + 1) THEN
            SWAP a(i), a(i + 1)
            changed = 1
        END IF
    NEXT i
    IF changed = 0 THEN EXIT FOR
NEXT last

PRINT "After: ";
FOR i = 1 TO n
    PRINT a(i);
NEXT i
PRINT
END
