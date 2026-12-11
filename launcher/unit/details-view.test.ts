import { expect, test } from "bun:test";
import { keepRowWhole, shiftToShow } from "../src/pages/mods/detailsView";

const view = { top: 100, bottom: 300 };

test("a span already inside the view does not move the scroller", () => {
  expect(shiftToShow({ top: 120, bottom: 160 }, view)).toBe(0);
  expect(shiftToShow({ top: 100, bottom: 300 }, view)).toBe(0);
});

test("a span below the view scrolls down by the least that shows it", () => {
  // a row left behind the panel: its bottom is 44 px past the list's new bottom
  expect(shiftToShow({ top: 296, bottom: 344 }, view)).toBe(44);
  expect(shiftToShow({ top: 296, bottom: 344 }, view, 4)).toBe(48);
});

test("a span above the view scrolls up by the least that shows it", () => {
  expect(shiftToShow({ top: 70, bottom: 114 }, view)).toBe(-30);
  expect(shiftToShow({ top: 70, bottom: 114 }, view, 2)).toBe(-32);
});

test("a span taller than the view lines its top up with the view's top", () => {
  expect(shiftToShow({ top: 150, bottom: 450 }, view)).toBe(50);
  expect(shiftToShow({ top: 40, bottom: 400 }, view)).toBe(-60);
});

test("keepRowWhole brings back a row cut by the list's edge, and leaves a row scrolled away", () => {
  const el = (top: number, bottom: number) => ({ getBoundingClientRect: () => ({ top, bottom }) }) as unknown as HTMLElement;
  const list = (scrollTop: number) => Object.assign(el(100, 300), { scrollTop, parentElement: null });
  const cut = list(50);
  keepRowWhole(cut, el(280, 324), null); // its bottom 24 px past the list's (2 px margin)
  expect(cut.scrollTop).toBe(76);
  const whole = list(50);
  keepRowWhole(whole, el(200, 244), null);
  expect(whole.scrollTop).toBe(50);
  const away = list(50);
  keepRowWhole(away, el(400, 444), null);
  expect(away.scrollTop).toBe(50);
  const above = list(50);
  keepRowWhole(above, el(80, 124), null); // cut at the top
  expect(above.scrollTop).toBe(28);
});
