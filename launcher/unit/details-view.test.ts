import { expect, test } from "bun:test";
import { shiftToShow } from "../src/pages/mods/detailsView";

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
