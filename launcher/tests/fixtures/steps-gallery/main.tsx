// A page of every state of the step indicator at every size and in the launcher's own surroundings, for
// tests/step-track.spec.ts (assertions, and the screenshots when SHOTS_DIR is set). Served by the dev server:
// /tests/fixtures/steps-gallery/index.html?theme=festive  (the default look, or the festive season's)
import { createRoot } from "react-dom/client";
import "../../../src/i18n/locales";
import { setLanguage } from "../../../src/i18n";
import "../../../src/theme/base.css";
import "../../../src/theme/festive.css";
import "../../../src/pages/servers/servers-list.css";
import { Badge, StepPip, StepTrack, TaskProgress, type PipState } from "../../../src/ui";
import type { Task } from "../../../src/api/commands";

setLanguage("en");
const theme = new URLSearchParams(location.search).get("theme");

const task = (id: string, title: string, state: Task["state"], progress: number | null, message: string | null): Task =>
  ({ id, kind: "gallery", title, state, progress, message, started: "2026-12-11T12:00:00Z", finished: state === "running" ? null : "2026-12-11T12:01:00Z" });

const ROWS: { name: string; step: number; end?: "failed" | "canceled" }[] = [
  { name: "waiting", step: -1 },
  { name: "step 1 running", step: 0 },
  { name: "step 2 running", step: 1 },
  { name: "step 3 running", step: 2 },
  { name: "all done", step: 3 },
  { name: "failed at 2", step: 1, end: "failed" },
  { name: "canceled at 2", step: 1, end: "canceled" },
];
const PIPS: PipState[] = ["pending", "active", "done", "failed", "canceled"];
const TASKS: Task[] = [
  task("t1", "Install Kiln", "running", 0.15, "downloading kiln-runtime-0.2.0-dev.zip"),
  task("t2", "Cook mods", "running", 0.55, "Cooking New Items (1 of 1)"),
  task("t3", "Check the game files", "running", null, "checking files"),
  task("t4", "Install Kiln", "done", 1, null),
  task("t5", "Install Kiln", "failed", 0.55, "The folder is read-only"),
  task("t6", "Cook mods", "canceled", 0.3, null),
];

function Section({ id, title, children }: { id: string; title: string; children: React.ReactNode }) {
  return <section data-shot={id} className="g-sec"><h2 className="g-h">{title}</h2>{children}</section>;
}

function Gallery() {
  return (
    <div className="k-app is-sheet g-root" data-theme={theme === "festive" ? "festive" : undefined}>
      <style>{`
        .g-root { width: max-content; height: auto; min-height: 0; min-width: 0; overflow: visible; padding: 28px 32px 40px; display: grid; grid-template-columns: repeat(3, max-content); gap: 36px 56px; align-items: start; background: var(--k-bg-1); }
        .g-sec { display: flex; flex-direction: column; gap: 10px; padding: 14px 16px 16px; background: var(--k-bg-2); border-radius: var(--k-radius-m); }
        .g-h { margin: 0 0 4px; font: 500 16px var(--k-font-label); color: var(--k-text-2); }
        .g-row { display: flex; align-items: center; gap: 16px; min-height: 30px; }
        .g-row > span.g-n { width: 120px; flex: none; font-size: 15px; color: var(--k-text-2); }
        .g-pips { display: flex; gap: 22px; align-items: flex-end; }
        .g-pips > div { display: flex; flex-direction: column; align-items: center; gap: 6px; font-size: 14px; color: var(--k-text-2); }
        .g-wide { grid-column: span 2; }
        .g-col { display: flex; flex-direction: column; gap: 10px; }
        .g-tasks { width: 380px; }
        .g-list { width: 520px; }
      `}</style>
      <Section id="pack-normal" title="Full size">
        {ROWS.map((r) => <div className="g-row" key={r.name}><span className="g-n">{r.name}</span><StepTrack step={r.step} end={r.end} /></div>)}
      </Section>
      <Section id="pack-small" title="Small">
        {ROWS.map((r) => <div className="g-row" key={r.name}><span className="g-n">{r.name}</span><StepTrack step={r.step} end={r.end} small /></div>)}
      </Section>
      <Section id="pips" title="One step (wizard, stage track)">
        <div className="g-pips">{PIPS.map((s) => <div key={s}><StepPip state={s} /><span>{s}</span></div>)}</div>
        <h2 className="g-h" style={{ marginTop: 10 }}>The wizard's list</h2>
        <ul className="k-wiz-steps g-list">
          {([["Copy the game files", "done", "copied 41 files", "12 s"], ["Install Kiln 0.2.0-dev.30.4", "running", "installing runtime/", "4 s"], ["Start the server", "pending", "", ""],
            ["Check the folder", "failed", "disk write failure", "2 s"], ["Back it up", "canceled", "", "1 s"]] as const).map(([name, st, sub, time]) => (
            <li key={name} className={`k-wiz-step ${st}`}>
              <span className="k-wiz-pip" aria-hidden><StepPip state={st === "running" ? "active" : st === "pending" ? "pending" : st} /></span>
              <span className="k-wiz-step-name"><span>{name}</span><small>{sub}</small></span>
              <span className="k-wiz-step-time k-mono">{time}</span>
            </li>
          ))}
        </ul>
      </Section>
      <Section id="tasks" title="Task progress (the header's tray list)">
        <div className="g-col g-tasks">{TASKS.map((tk) => <TaskProgress key={tk.id} task={tk} cancel />)}</div>
      </Section>
      <Section id="rows" title="A server's row, the tray button, the activity head">
        <div className="g-col">
          <div className="k-sact-cell k-srow-live" data-flow="deploy"><span className="k-srow-live-top"><Badge tone="ember">Updating</Badge>
            <StepTrack step={1} count={3} small label="Install Kiln 0.2.0-dev.30.4" /><span className="k-mono k-muted k-srow-time">14 s</span></span>
            <span className="k-srow-live-step">2 of 3: Install Kiln 0.2.0-dev.30.4</span></div>
          <div className="k-sact-cell k-srow-live" data-flow="start"><span className="k-srow-live-top"><Badge tone="ember">Starting</Badge>
            <StepTrack step={0} count={5} small label="Check the files" /><span className="k-mono k-muted k-srow-time">3 s</span></span>
            <span className="k-srow-live-step">1 of 5: Check the files</span></div>
          <div className="k-tray" style={{ alignSelf: "flex-start" }}><button type="button" className="k-tray-btn"><span className="k-sc">Cook mods and 1 more</span><StepTrack step={1} small /></button></div>
          <div className="k-sact" style={{ margin: 0 }}><div className="k-sact-head"><StepTrack step={2} small /><span className="k-sact-title">Starting Lab server</span><span className="k-sact-time">41 s</span></div></div>
        </div>
      </Section>
      <Section id="stages" title="Overview's stage track and Play's boot stages">
        <div className="g-col" style={{ width: 600 }}>
          <ol className="k-strack" style={{ gridTemplateColumns: "repeat(5, minmax(0, 1fr))" }}>
            {([["Prepare", "done", "files checked"], ["Wine", "done", "prefix ready"], ["Launch", "now", "starting the server"], ["World", "", "loading the world"], ["Online", "", "players can join"]] as const).map(([x, cls, d]) => (
              <li key={x} className={cls}><StepPip state={cls === "done" ? "done" : cls === "now" ? "active" : "pending"} /><b>{x}</b><span className="d">{d}</span></li>
            ))}
          </ol>
          <ol className="k-boot" style={{ marginTop: 14 }}>
            {["Kiln", "Game files", "Starting the game"].map((label, i) => (
              <li key={label}><StepTrack step={i < 1 ? 1 : i === 1 ? 0 : -1} count={1} /><span className="k-sc" style={{ color: i <= 1 ? "var(--k-text-0)" : "var(--k-text-2)" }}>{label}</span></li>
            ))}
          </ol>
          <div className="k-row" style={{ gap: 12 }}><StepTrack step={0} count={3} /><span className="k-sc">Waiting for you to sign in</span></div>
        </div>
      </Section>
    </div>
  );
}

createRoot(document.getElementById("root")!).render(<Gallery />);
