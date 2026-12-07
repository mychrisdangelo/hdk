---
name: tidbyt-docs
description: Keep planning.md, docs/architecture.html and docs/presentation.html in sync with the code. Use after finishing a milestone, changing architecture/protocol, or when asked to update the plan/docs/presentation/quiz.
---
# Keep the living docs current

After any meaningful change:
1. `planning.md` — tick finished tasks, add a dated line to the Log, update Decisions/Open questions.
2. `docs/architecture.html` — update the component diagram, module table, HTTP API table and sequence diagrams if any interface changed. Diagrams are inline SVG; keep the pixel style.
3. `docs/presentation.html` — update the affected slides and make sure every quiz question still has a correct answer that matches the code. Add a question for each new major concept.
4. Open both HTML files (`open docs/architecture.html`) or screenshot them so the user can review, and summarise what changed.
