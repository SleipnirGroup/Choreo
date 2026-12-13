import { readFile, writeFile } from "node:fs/promises";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const output = resolve(
  root,
  "cpp/include/choreo/document/codegen_language.hpp"
);
const args = process.argv.slice(2);
if (args.length > 1 || (args.length === 1 && args[0] !== "--check")) {
  throw new Error("Usage: node generate-cpp-enums.mjs [--check]");
}

const schema = JSON.parse(
  await readFile(resolve(root, "project.schema.json"), "utf8")
);
const language = schema.$defs.CodeGenConfig.properties.language;
const values = language.enum;
const names = language["x-choreo-cpp-enum-names"];
if (
  language.type !== "string" ||
  !Array.isArray(values) ||
  values.length === 0 ||
  !values.every(
    (value) => typeof value === "string" && /^[ -~]+$/.test(value)
  ) ||
  new Set(values).size !== values.length ||
  !Array.isArray(names) ||
  names.length !== values.length ||
  !names.every(
    (name) =>
      typeof name === "string" &&
      /^[A-Z][A-Za-z0-9]*$/.test(name) &&
      name !== "Unspecified"
  ) ||
  new Set(names).size !== names.length
) {
  throw new Error("Invalid C++ code generation language enum schema");
}

const enumMembers = names.map((name) => `  ${name},`).join("\n");
const toStringCases = names
  .map(
    (name, index) =>
      `    case CodeGenLanguage::${name}:\n      return ${JSON.stringify(values[index])};`
  )
  .join("\n");
const fromStringCases = names
  .map(
    (name, index) =>
      `  if (value == ${JSON.stringify(values[index])}) {\n    return CodeGenLanguage::${name};\n  }`
  )
  .join("\n");
const generated = `// Copyright (c) Choreo contributors

// Generated from document/project.schema.json. Do not edit by hand.

#pragma once

#include <stdexcept>
#include <string_view>

namespace choreo::document {

enum class CodeGenLanguage {
  // The required language has not been set; this value cannot be serialized.
  Unspecified,
${enumMembers}
};

inline std::string_view CodeGenLanguageToString(CodeGenLanguage value) {
  switch (value) {
${toStringCases}
    case CodeGenLanguage::Unspecified:
      break;
  }
  throw std::invalid_argument("unsupported code generation language");
}

inline CodeGenLanguage CodeGenLanguageFromString(std::string_view value) {
${fromStringCases}
  throw std::invalid_argument("unsupported code generation language");
}

}  // namespace choreo::document
`;

if (args[0] === "--check") {
  const existing = await readFile(output, "utf8");
  if (existing !== generated) {
    throw new Error(
      "Generated C++ enums are stale. Run pnpm --filter @choreo/document generate."
    );
  }
  console.log("Generated C++ enums are up to date.");
} else {
  await writeFile(output, generated);
  console.log(
    "Generated document/cpp/include/choreo/document/codegen_language.hpp"
  );
}
