# Task 150: Close All Open Roadmap Issues

Status: in-progress
Type: feat
Issues: all open GitHub issues (#730-#1098, 329 total at start)

## Acceptance Criteria
- [ ] Implement 326 missing single-case richcodesample files from open issues
- [ ] Implement missing suite files for issues #846, #848, #850 and close suite issues
- [ ] Verify all new files execute cleanly under `./scripts/test.sh run` with zero `[FAIL]` markers
- [ ] Golden, negative, torture suites and differential harness remain green
- [ ] Close every open GitHub issue and push commits to `devv`

## Context / Notes
- Remaining single-case issues grouped by number: 730-835, 860-1098 excluding existing files.
- Suite issues #846 and #848 need minkowskiSumConvexPolygons, manacherLongestPalindromicSubstring, suffixArrayLcpKasaiLinear, delaunayTriangulationBowyerWatson.
- Suite issue #850 additionally needs bentleyOttmannLineIntersection and halfPlaneIntersectionDual.
- Progress: 0/326 single-case files, 0/6 suite files.
