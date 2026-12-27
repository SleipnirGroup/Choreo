export function projectRelativePath(
  fromPath: string,
  toPath: string,
  separator: string
): string {
  const from = fromPath.split(/[\\/]+/);
  const to = toPath.split(/[\\/]+/);
  const windows = separator === "\\";
  const equals = (a: string, b: string) =>
    windows ? a.toLowerCase() === b.toLowerCase() : a === b;
  const volume = (value: string) => {
    const unc = /^(?:\\\\|\/\/)([^\\/]+)[\\/]([^\\/]+)/.exec(value);
    return unc
      ? `${unc[1]}\\${unc[2]}`
      : (value.match(/^[a-zA-Z]:/)?.[0] ?? "");
  };
  if (
    (windows &&
      (!volume(fromPath) || !equals(volume(fromPath), volume(toPath)))) ||
    (!windows && (!fromPath.startsWith("/") || !toPath.startsWith("/")))
  ) {
    throw new Error("Choose a folder on the same drive as the project.");
  }
  let common = 0;
  while (
    common < from.length &&
    common < to.length &&
    equals(from[common], to[common])
  ) {
    common++;
  }
  return (
    [...from.slice(common).map(() => ".."), ...to.slice(common)].join(separator) ||
    "."
  );
}
