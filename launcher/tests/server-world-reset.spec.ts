// Reset world (0.2.0-dev.32.37, Pawz's ask for modpack testing): "Reset the world" on a server's World rules page, there
// while the server is stopped too. The dialog names the server, says what happens in order (the stop only when it runs),
// asks for the name typed and whether to start again; then one flow in the server's activity: [stop] -> back up and reset
// (server_world_reset: the backup on the Backups list first) -> [start]. The done toast names the backup, offers Backups,
// and Start when the server was not started again. A rented server's page says its host's panel resets it, with the
// panel's button. Browser mock (src/api/mock.ts server_world_reset, `__kilnMock.worldResets`); the reset itself:
// crates/kiln-manage/src/server/tests.rs a_world_reset_*.
//   bun x playwright test tests/server-world-reset.spec.ts
import { expect, test, type Page } from "@playwright/test";

const LOAD = { timeout: 30_000 };
const FLOW = { timeout: 20_000 };

type Mock = {
  setServer: (o: { running: boolean }) => void;
  worldResets: () => string[];
  calls: () => string[];
  opened: () => string[];
};
const mock = <A extends unknown[], T>(page: Page, f: (m: Mock, ...a: A) => T, ...args: A) =>
  page.evaluate(`(${f.toString()})(window.__kilnMock, ...${JSON.stringify(args)})`) as Promise<T>;

async function open(page: Page, route: string) {
  await page.goto(`/#${route}`);
  await page.locator(".k-splash").waitFor({ state: "detached" });
  await page.waitForFunction(() => !!(window as unknown as { __kilnMock?: unknown }).__kilnMock);
}
const go = (page: Page, route: string) => page.evaluate((r) => { location.hash = r; }, route);
const card = (page: Page) => page.getByTestId("world-reset");
const toastWith = (page: Page, text: string) => page.locator(".k-toast").filter({ has: page.locator(".k-toast-title", { hasText: text }) });

async function openDialog(page: Page) {
  await card(page).getByRole("button", { name: "Reset the world…" }).click();
  const d = page.getByRole("dialog", { name: "Reset the world of Lab server?" });
  await expect(d).toBeVisible();
  return d;
}

test("a running server: stop, back up and reset, start again, after the name is typed", async ({ page }) => {
  await open(page, "/servers/lab/admin/world");
  await expect(card(page)).toBeVisible(LOAD);
  await expect(card(page)).toContainText("The current world goes into Backups first.");
  const d = await openDialog(page);
  await expect(d).toContainText("The server stops. Players online are disconnected.");
  await expect(d).toContainText("You find the backup on the Backups tab.");
  await expect(d).toContainText("The next start makes a fresh world.");
  await expect(d.getByRole("switch", { name: "Start the server again afterwards" })).toBeChecked();
  // nothing happens before the server's name is typed
  const action = d.getByRole("button", { name: "Reset the world" });
  await expect(action).toBeDisabled();
  await d.locator("#k-confirm-word").fill("Lab");
  await expect(action).toBeDisabled();
  await d.locator("#k-confirm-word").fill("Lab server");
  await action.click();
  await expect(d).toBeHidden();
  // one flow, in the server's activity: done with the backup's name, and the server runs again
  await expect.poll(() => mock(page, (m) => m.worldResets()), FLOW).toEqual(["lab"]);
  const done = toastWith(page, "The world of Lab server was reset");
  await expect(done).toBeVisible(FLOW);
  await expect(done).toContainText("The old world is in Backups: lab-savegame-");
  await expect(done.getByRole("button", { name: "Start" })).toHaveCount(0);
  expect(await mock(page, (m) => m.worldResets())).toEqual(["lab"]);
  const calls = (await mock(page, (m) => m.calls())).filter((c) => ["server_stop", "server_world_reset", "server_start"].includes(c));
  expect(calls).toEqual(["server_stop", "server_world_reset", "server_start"]);
});

test("a stopped server: the card is there offline, no stop, no start when switched off; the toast offers Start and Backups", async ({ page }) => {
  await open(page, "/servers/lab/overview");
  await mock(page, (m) => m.setServer({ running: false }));
  await go(page, "/servers/lab/admin/world");
  await expect(card(page)).toBeVisible(LOAD);
  const d = await openDialog(page);
  await expect(d).not.toContainText("The server stops.");
  await d.getByText("Start the server again afterwards").click();
  await expect(d.getByRole("switch", { name: "Start the server again afterwards" })).not.toBeChecked();
  await d.locator("#k-confirm-word").fill("Lab server");
  await d.getByRole("button", { name: "Reset the world" }).click();
  const done = toastWith(page, "The world of Lab server was reset");
  await expect(done).toBeVisible(FLOW);
  const calls = (await mock(page, (m) => m.calls())).filter((c) => ["server_stop", "server_world_reset", "server_start"].includes(c));
  expect(calls).toEqual(["server_world_reset"]);
  await expect(done.getByRole("button", { name: "Start" })).toBeVisible();
  const backup = (await done.locator(".k-toast-detail").innerText()).replace("The old world is in Backups: ", "").trim();
  expect(backup).toMatch(/^lab-savegame-.*\.tar\.gz$/);
  await done.getByRole("button", { name: "Backups" }).click();
  await expect(page).toHaveURL(/#\/servers\/lab\/backups$/);
  await expect(page.getByText(backup, { exact: true })).toBeVisible(LOAD);
});

test("a rented server's page: its host's panel resets the world", async ({ page }) => {
  await open(page, "/servers");
  await page.getByTestId("rented-open").click();
  const d = page.getByRole("dialog", { name: "Link a rented server" });
  await d.getByTestId("rented-name").fill("GTX Ember");
  await d.getByTestId("rented-protocol").selectOption("ftps-explicit");
  await d.getByTestId("rented-host").fill("203.0.113.7");
  await d.getByTestId("rented-user").fill("u123");
  await d.getByTestId("rented-password").fill("hunter2");
  await d.getByPlaceholder("https://").fill("https://panel.example.org/server/42");
  await d.getByTestId("rented-link").click();
  await d.getByTestId("rented-trust").click();
  await d.getByTestId("rented-link").click();
  await expect(page.getByTestId("rented-server")).toBeVisible(LOAD);
  const c = card(page);
  await expect(c).toHaveAttribute("data-kind", "rented");
  await expect(c).toContainText("reset its world from the host's panel");
  await expect(c.getByRole("button", { name: "Reset the world…" })).toHaveCount(0);
  await c.getByRole("button", { name: "Open the host's panel" }).click();
  await expect.poll(() => mock(page, (m) => m.opened())).toContain("https://panel.example.org/server/42");
});
