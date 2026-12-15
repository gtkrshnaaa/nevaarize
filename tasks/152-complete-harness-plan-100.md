# Task 152: Complete Full Harness Runtime Plan to 100/100

Status: in-progress
Type: feat
Issues: remaining plan milestones after task-151

## Acceptance Criteria
- [ ] Runtime scoping semantics fixed and regression-tested
- [ ] Stateful incremental JSON parser with chunked feed and error offsets
- [ ] Safe zero-copy string view handles for token slices
- [ ] Unix socket transport and HTTP adapter for harness
- [ ] Native session/job registry with backpressure and cooperative cancellation
- [ ] Worker process isolation with timeout and resource limits
- [ ] Capability sandbox controls for filesystem, network, and environment access
- [ ] Fuzz target for JSON parser/tokenizer
- [ ] Release packaging script and verifiable artifact checksums
- [ ] Node, Go, and Rust benchmark reference harnesses plus comparative results
- [ ] Full verification suites, docs, benchmarks, and pushes to devv and main

## Context / Notes
- Syntax and keyword set remain frozen. All additions are stdlib or internal runtime changes.
