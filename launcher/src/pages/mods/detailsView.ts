// Keeping the mod details panel and the row it shows in view (pages/mods/MainList.tsx). The panel never lies over the
// list: beside it where the Play column is wide enough, under it where it is not (theme/base.css). Either way it takes
// room the list had (its width or its height), so the list's visible part changes as the panel opens, and a row low in
// the list could be left outside it. These helpers put the row back in sight and, in a short window where the column
// around the list scrolls, bring the panel into sight with it.

/** A vertical span in viewport pixels (a rect's top and bottom). */
export interface Span {
  top: number;
  bottom: number;
}

/** How far a scroller has to move (px, positive = down) for `span` to sit inside `view`: 0 when it already does, else
 *  the least that does it. A span taller than the view lines its top up with the view's top. */
export function shiftToShow(span: Span, view: Span, margin = 0): number {
  const room = view.bottom - view.top - 2 * margin;
  if (span.bottom - span.top > room || span.top < view.top + margin) return span.top - (view.top + margin);
  if (span.bottom > view.bottom - margin) return span.bottom - (view.bottom - margin);
  return 0;
}

/** The nearest ancestor that scrolls vertically (the Play page's column around the list in a short window). */
export function scrollParentOf(el: HTMLElement): HTMLElement | null {
  for (let p = el.parentElement; p; p = p.parentElement) {
    const o = getComputedStyle(p).overflowY;
    if (o === "auto" || o === "scroll") return p;
  }
  return null;
}

/** After the details panel opened (or moved to another row): the row shows inside the list's own view, and inside the
 *  column's; where the column scrolls and the row and the panel fit in it together, it shows both, else the row. Only
 *  the list and its nearest scrolling ancestor move, by the least that is needed: never an ancestor above them, and
 *  nothing moves when the row and the panel are in sight already. */
export function revealDetail(list: HTMLElement, row: HTMLElement, panel: HTMLElement | null): void {
  list.scrollTop += shiftToShow(row.getBoundingClientRect(), list.getBoundingClientRect(), 2);
  const column = scrollParentOf(list);
  if (!column) return;
  const view = column.getBoundingClientRect();
  const r = row.getBoundingClientRect();
  const p = panel?.getBoundingClientRect();
  const both = p ? { top: Math.min(r.top, p.top), bottom: Math.max(r.bottom, p.bottom) } : r;
  column.scrollTop += shiftToShow(both.bottom - both.top <= view.bottom - view.top ? both : r, view);
}

/** The list (or the strip above it) changed size while the panel shows `row`: a row partly cut off by the list's edge, or
 *  by the edge of the column that scrolls around it (`column`, a short window), is scrolled back whole into sight, the
 *  list first; a row wholly out of sight (scrolled away by the player) is left where it is. */
export function keepRowWhole(list: HTMLElement, row: HTMLElement, column: HTMLElement | null = null): void {
  const cut = (view: Span) => {
    const r = row.getBoundingClientRect();
    return r.bottom > view.top && r.top < view.bottom ? shiftToShow(r, view, 2) : 0;
  };
  list.scrollTop += cut(list.getBoundingClientRect());
  if (column) column.scrollTop += cut(column.getBoundingClientRect());
}
