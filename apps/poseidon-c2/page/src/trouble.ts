export function whileSame(words: string, about: () => readonly unknown[], then = about()) {
  return () => (about().every((one, i) => one === then[i]) ? words : "");
}
