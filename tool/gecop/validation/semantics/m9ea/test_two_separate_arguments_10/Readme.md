# Semantics M9EA

This [test](.) is exercising the semantics rule [M9EA](../Readme.md).

### Description

In this test, feature `BB.h` has two separate arguments. The region of the first argument is available. The region of the second argument is already locked because it is a formal argument of its caller `BB.g`. But this region is still busy executing some code which will eventually call some code on the region of the first argument. So `BB.h` has to wait for the region of the second argument to be
available, despite being locked, otherwise this will result in a deadlock.

### Notes

* With ISE Eiffel (as of 25.12.9.8922 and after), execution hangs because `BB.h` locked the region of the first argument before the region of the second argument was available. 
