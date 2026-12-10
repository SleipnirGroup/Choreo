import type { CompletionItem } from "./types";

export type SnippetTabstop = NonNullable<
  CompletionItem["edit"]["tabstops"]
>[number];

export interface SnippetSession {
  tabstops: SnippetTabstop[];
  activeTabstop: number;
  finalCursor: number;
}

export function adjustSnippetForEdit(
  snippet: SnippetSession,
  previous: string,
  next: string
): SnippetSession | null {
  let start = 0;
  while (
    start < previous.length &&
    start < next.length &&
    previous[start] === next[start]
  ) {
    start += 1;
  }
  let previousEnd = previous.length;
  let nextEnd = next.length;
  while (
    previousEnd > start &&
    nextEnd > start &&
    previous[previousEnd - 1] === next[nextEnd - 1]
  ) {
    previousEnd -= 1;
    nextEnd -= 1;
  }
  const delta = nextEnd - previousEnd;
  const active = snippet.tabstops[snippet.activeTabstop];
  if (!active || start < active.start || previousEnd > active.end) {
    return null;
  }
  return {
    ...snippet,
    tabstops: snippet.tabstops.map((tabstop, index) => {
      if (index === snippet.activeTabstop) {
        return {
          ...tabstop,
          end: Math.max(tabstop.start, tabstop.end + delta)
        };
      }
      if (tabstop.start >= previousEnd) {
        return {
          ...tabstop,
          start: tabstop.start + delta,
          end: tabstop.end + delta
        };
      }
      return tabstop;
    }),
    finalCursor:
      start <= snippet.finalCursor
        ? snippet.finalCursor + delta
        : snippet.finalCursor
  };
}

export function nextSnippetStop(snippet: SnippetSession, backwards: boolean) {
  const index = snippet.activeTabstop + (backwards ? -1 : 1);
  if (index < 0) return { kind: "cancel" } as const;
  if (index >= snippet.tabstops.length) {
    return { kind: "finish", cursor: snippet.finalCursor } as const;
  }
  return {
    kind: "tabstop",
    snippet: { ...snippet, activeTabstop: index },
    tabstop: snippet.tabstops[index]
  } as const;
}
