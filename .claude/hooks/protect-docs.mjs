// PreToolUse hook: subagents may read project documents but not change them; only the coordinator may.
// shortcut: catches direct edits and common shell writes, not a script that writes the file; the coordinator checks the diff.
import { readFileSync } from "node:fs";

const DOC = String.raw`(?:Docs/|council-notes/|(?:AGENTS|CLAUDE|PLAN|PRODUCT|DESIGN)\.md\b|\.claude/(?:hooks|settings))`;
const WRITERS = String.raw`(?:sed\s+(?:-\w+\s+)*-\w*i|perl\s+-\w*i|rm|mv|cp|tee|truncate|git\s+(?:checkout|restore|rm|mv)|Set-Content|Add-Content|Out-File|Remove-Item|Move-Item|Copy-Item)`;

export function blocked(input) {
  if (!input.agent_id) return false;
  const tool = input.tool_input ?? {};
  const path = tool.file_path ?? tool.notebook_path;
  if (path) {
    const root = (input.cwd ?? "").replaceAll("\\", "/").toLowerCase();
    let file = path.replaceAll("\\", "/");
    if (root && file.toLowerCase().startsWith(root + "/")) file = file.slice(root.length + 1);
    return new RegExp(`^(?:.*/Game Engine/)?${DOC}`, "i").test(file);
  }
  const command = (tool.command ?? "").replaceAll("\\", "/");
  return new RegExp(`>\\s*["']?[^\\s|;&<>"']*${DOC}`, "i").test(command)
    || new RegExp(`(?:^|[\\s;&|(])${WRITERS}\\b[^;|&\\n]*${DOC}`, "i").test(command);
}

if (process.argv[2] === "--self-test") {
  const cwd = "C:\\Users\\x\\Game Engine";
  const check = (want, tool_input, agent_id = "a1") => {
    if (blocked({ agent_id, cwd, tool_input }) !== want) throw new Error(`expected ${want}: ${JSON.stringify(tool_input)}`);
  };
  check(true, { file_path: cwd + "\\Docs\\Architecture\\RESEARCH_DECISIONS.md" });
  check(true, { file_path: cwd + "\\PLAN.md" });
  check(false, { file_path: cwd + "\\PLAN.md" }, null);
  check(false, { file_path: cwd + "\\HANDOFF.md" });
  check(false, { file_path: cwd + "\\Engine\\src\\Engine\\OWNERSHIP.md" });
  check(true, { command: "sed -i 's/a/b/' Docs/VERIFICATION.md" });
  check(true, { command: "echo x >> 'AGENTS.md'" });
  check(true, { command: "git checkout -- Docs/README.md" });
  check(false, { command: "grep -n build Docs/VERIFICATION.md > output/log.txt" });
  check(false, { command: "sed -n '1,5p' PLAN.md" });
  check(false, { command: "git commit -m 'renderer: x' && git push" });
  console.log("protect-docs self-test passed");
} else if (blocked(JSON.parse(readFileSync(0, "utf8")))) {
  console.error("Project documents are read-only for agents. Put the proposed change in your report; the coordinator decides.");
  process.exit(2);
}
