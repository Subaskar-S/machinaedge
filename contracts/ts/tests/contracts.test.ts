import { readdirSync, readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

import Ajv2020 from "ajv/dist/2020";
import addFormats from "ajv-formats";
import { describe, expect, it } from "vitest";

import { zodSchemas } from "../src/index";

const root = join(dirname(fileURLToPath(import.meta.url)), "..", "..", "..");
const schemaDir = join(root, "contracts", "schemas");
const exampleDir = join(root, "contracts", "examples");

const readJson = (path: string): unknown => JSON.parse(readFileSync(path, "utf-8"));

const ajv = new Ajv2020({ strict: false, allErrors: true });
addFormats(ajv);
for (const file of readdirSync(schemaDir).filter((f) => f.endsWith(".schema.json"))) {
  ajv.addSchema(readJson(join(schemaDir, file)) as object);
}

const examples = (kind: "valid" | "invalid") =>
  readdirSync(join(exampleDir, kind))
    .filter((f) => f.endsWith(".json"))
    .map((file) => ({
      file,
      prefix: file.split(".")[0] ?? "",
      data: readJson(join(exampleDir, kind, file)),
    }));

const ajvValidate = (prefix: string, data: unknown): boolean => {
  const validate = ajv.getSchema(`https://schemas.machinaedge.dev/${prefix}.v1.schema.json`);
  if (validate === undefined) throw new Error(`no schema for ${prefix}`);
  return validate(data) === true;
};

const zodValidate = (prefix: string, data: unknown): boolean | undefined => {
  const schema = (
    zodSchemas as Record<string, { safeParse: (d: unknown) => { success: boolean } }>
  )[prefix];
  return schema?.safeParse(data).success;
};

describe("valid examples", () => {
  for (const { file, prefix, data } of examples("valid")) {
    it(`${file} passes JSON Schema and Zod`, () => {
      expect(ajvValidate(prefix, data)).toBe(true);
      const zod = zodValidate(prefix, data);
      if (zod !== undefined) expect(zod).toBe(true);
    });
  }
});

describe("invalid examples", () => {
  for (const { file, prefix, data } of examples("invalid")) {
    it(`${file} is rejected by JSON Schema and Zod`, () => {
      expect(ajvValidate(prefix, data)).toBe(false);
      const zod = zodValidate(prefix, data);
      if (zod !== undefined) expect(zod).toBe(false);
    });
  }
});

describe("zod coverage", () => {
  it("every contract except machine-config has a Zod schema", () => {
    const prefixes = new Set(examples("valid").map((e) => e.prefix));
    prefixes.delete("machine-config");
    expect([...prefixes].sort()).toEqual(Object.keys(zodSchemas).sort());
  });
});
