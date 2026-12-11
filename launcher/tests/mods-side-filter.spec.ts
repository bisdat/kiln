// The main list's side filter (docs/kiln/launcher/app.md, "The list of every mod"): chips under the bar for where a
// mod runs, from the `side` of its manifest: Server, Both, Client, and Unknown for a mod nothing says it of (a mod in
// the game folder). Browser mock only: the seeded launcher (src/api/mock.ts) has a Library of 22 mods: 3 for the server
// (Big Stacks, chestsort.dll, private-chests), 10 for both and 9 for the client, and the game folder's mods, which
// have no side on record.
import { expect, test, type Page } from "@playwright/test";

async function desktop(page: Page, route = "/") {
  await page.goto(`/#${route}`);
  await page.locator(".k-splash").waitFor({ state: "detached" });
}
const list = (page: Page) => page.locator(".k-hero").getByRole("list", { name: "Mods" });
const row = (page: Page, name: string) => list(page).getByRole("listitem").filter({ has: page.getByText(name, { exact: true }) });
const group = (page: Page) => page.locator(".k-hero").getByRole("radiogroup", { name: "Runs on" });
const chip = (page: Page, name: string) => group(page).getByRole("radio", { name: new RegExp(`^${name}\\b`) });
/** The number on a chip ("Server 3"). */
const count = async (page: Page, name: string) => Number((await chip(page, name).innerText()).replace(/\D+/g, ""));
const SERVER = ["Big Stacks", "chestsort.dll", "private-chests"];

test("the list has a side filter: All, Server, Both, Client and Unknown, each with its count", async ({ page }) => {
  await desktop(page);
  await expect(row(page, "New Items")).toBeVisible({ timeout: 10_000 });
  await expect(group(page).getByRole("radio")).toHaveText([/^All \d+$/, /^Server 3$/, /^Both 10$/, /^Client 9$/, /^Unknown \d+$/]);
  await expect(chip(page, "All")).toHaveAttribute("aria-checked", "true");
  // what each one means, on hover
  await expect(chip(page, "Server")).toHaveAttribute("title", "Mods that load on the server only.");
  await expect(chip(page, "Both")).toHaveAttribute("title", "Mods that load on the server and in the player's game.");
  await expect(chip(page, "Client")).toHaveAttribute("title", "Mods that load in the player's game only.");
  await expect(chip(page, "Unknown")).toHaveAttribute("title", "Mods whose files do not say where they run.");
  // every mod is in one of them
  expect(await count(page, "All")).toBe((await count(page, "Server")) + (await count(page, "Both")) + (await count(page, "Client")) + (await count(page, "Unknown")));
  expect(await count(page, "All")).toBe(await list(page).getByRole("listitem").count());
});

test("Server, Both and Client each keep only the mods that run there; All brings every mod back", async ({ page }) => {
  await desktop(page);
  await expect(row(page, "New Items")).toBeVisible({ timeout: 10_000 });
  const all = await list(page).getByRole("listitem").count();

  await chip(page, "Server").click();
  await expect(chip(page, "Server")).toHaveAttribute("aria-checked", "true");
  await expect(list(page).getByRole("listitem")).toHaveCount(3);
  for (const name of SERVER) await expect(row(page, name), name).toBeVisible();
  await expect(row(page, "New Items")).toHaveCount(0);
  await expect(row(page, "Creative Mode")).toHaveCount(0);
  // the filter says how many of the list are shown
  await expect(page.locator(".k-hero .k-mods-find")).toContainText(`3/${all}`);

  await chip(page, "Both").click();
  await expect(list(page).getByRole("listitem")).toHaveCount(10);
  for (const name of ["New Items", "Better Chests", "Lanterns", "Loot Tables X"]) await expect(row(page, name), name).toBeVisible();
  for (const name of [...SERVER, "Creative Mode"]) await expect(row(page, name), name).toHaveCount(0);

  await chip(page, "Client").click();
  await expect(list(page).getByRole("listitem")).toHaveCount(9);
  for (const name of ["Creative Mode", "More Hotbars", "Night Sky", "my-plugin.dll"]) await expect(row(page, name), name).toBeVisible();
  for (const name of [...SERVER, "New Items"]) await expect(row(page, name), name).toHaveCount(0);

  await chip(page, "All").click();
  await expect(list(page).getByRole("listitem")).toHaveCount(all);
  await expect(page.locator(".k-hero .k-mods-find")).not.toContainText("/");
});

test("a mod with no known side stays in the list under All, and Unknown names exactly those", async ({ page }) => {
  await desktop(page);
  await expect(row(page, "New Items")).toBeVisible({ timeout: 10_000 });
  // a mod found in the game folder has no side on record
  await expect(row(page, "Hoarder's Helper")).toBeVisible();
  await chip(page, "Unknown").click();
  await expect(row(page, "Hoarder's Helper")).toBeVisible();
  await expect(row(page, "New Items")).toHaveCount(0);
  await expect(row(page, "Big Stacks")).toHaveCount(0);
  await expect(list(page).getByRole("listitem")).toHaveCount(await count(page, "Unknown"));
  // the others do not show it: Server, Both and Client each leave it out
  for (const side of ["Server", "Both", "Client"]) {
    await chip(page, side).click();
    await expect(row(page, "Hoarder's Helper"), side).toHaveCount(0);
  }
  await chip(page, "All").click();
  await expect(row(page, "Hoarder's Helper")).toBeVisible();
});

test("the side filter works with the name filter and the kind, and the chips count what is left of them", async ({ page }) => {
  await desktop(page);
  await expect(row(page, "New Items")).toBeVisible({ timeout: 10_000 });
  await chip(page, "Server").click();
  await page.locator(".k-hero").getByLabel("Filter", { exact: true }).fill("chest");
  // Better Chests runs on both: only chestsort.dll and private-chests are for the server
  await expect(list(page).getByRole("listitem")).toHaveCount(2);
  await expect(row(page, "chestsort.dll")).toBeVisible();
  await expect(row(page, "private-chests")).toBeVisible();
  await expect(row(page, "Better Chests")).toHaveCount(0);
  await expect(group(page).getByRole("radio")).toHaveText([/^All 3$/, /^Server 2$/, /^Both 1$/, /^Client 0$/, /^Unknown 0$/]);
  await chip(page, "Both").click();
  await expect(row(page, "Better Chests")).toBeVisible();
  await expect(row(page, "chestsort.dll")).toHaveCount(0);

  // the kind and the side together
  await page.locator(".k-hero").getByLabel("Filter", { exact: true }).fill("");
  await page.getByRole("combobox", { name: "Kind" }).selectOption({ label: "Native" });
  await chip(page, "Client").click();
  await expect(list(page).getByRole("listitem")).toHaveCount(4);
  await expect(row(page, "FPS Unlock")).toBeVisible();
  await chip(page, "Server").click();
  await expect(list(page).getByRole("listitem")).toHaveCount(1);
  await expect(list(page).getByText("No mod matches that.")).toBeVisible();
});

test("All on and All off take the rows the side filter shows", async ({ page }) => {
  await desktop(page);
  await expect(row(page, "New Items")).toBeVisible({ timeout: 10_000 });
  await page.locator(".k-hero .k-mods-bar").getByRole("button", { name: "More list actions" }).click();
  await expect(page.getByRole("menuitem", { name: /^All on \(\d+\)$/ })).toBeVisible();
  await page.keyboard.press("Escape");
  await chip(page, "Server").click();
  await page.locator(".k-hero .k-mods-bar").getByRole("button", { name: "More list actions" }).click();
  await expect(page.getByRole("menuitem", { name: /^Shown on \(\d+\)$/ })).toBeVisible();
  await expect(page.getByRole("menuitem", { name: /^All on \(\d+\)$/ })).toHaveCount(0);
});

test("the arrow keys move along the chips", async ({ page }) => {
  await desktop(page);
  await expect(row(page, "New Items")).toBeVisible({ timeout: 10_000 });
  await chip(page, "All").focus();
  await page.keyboard.press("ArrowRight");
  await expect(chip(page, "Server")).toHaveAttribute("aria-checked", "true");
  await expect(list(page).getByRole("listitem")).toHaveCount(3);
  await page.keyboard.press("ArrowRight");
  await expect(chip(page, "Both")).toHaveAttribute("aria-checked", "true");
});
