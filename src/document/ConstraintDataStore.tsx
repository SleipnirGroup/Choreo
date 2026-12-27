import {
  applySnapshot,
  type Instance,
  type SnapshotIn,
  types
} from "mobx-state-tree";
import {
  ConstraintDefinitions,
  type ConstraintData,
  type ConstraintDataTypeMap,
  type ConstraintDefinition,
  type ConstraintKey,
  type ConstraintPropertyDefinition,
  type ConstraintPropertyType
} from "./UIData";
import { RotationExpressionStore } from "./RotationExpressionStore";
import { ScalarExpressionStore } from "./ScalarExpressionStore";
import { TranslationExpressionStore } from "./TranslationExpressionStore";

const ExpressionStore = types.union(
  {
    dispatcher: (snapshot) => {
      switch (snapshot.kind) {
        case "scalar":
          return ScalarExpressionStore;
        case "translation":
          return TranslationExpressionStore;
        case "rotation":
          return RotationExpressionStore;
        default:
          throw new Error("Unknown constraint expression kind");
      }
    }
  },
  ScalarExpressionStore,
  TranslationExpressionStore,
  RotationExpressionStore
);

export type ConstraintExpression = Instance<typeof ExpressionStore>;

const ConstraintDataStore = types
  .model("ConstraintData", {
    type: types.enumeration<ConstraintKey>(
      Object.keys(ConstraintDefinitions) as ConstraintKey[]
    ),
    properties: types.map(ExpressionStore)
  })
  .views((self) => ({
    get def() {
      return ConstraintDefinitions[self.type];
    },
    getProperty(name: string): ConstraintExpression {
      const property = self.properties.get(name);
      if (!property) throw new Error(`Unknown constraint property: ${name}`);
      return property;
    },
    get serialize(): ConstraintData {
      const result = { type: self.type };
      for (const name of Object.keys(ConstraintDefinitions[self.type].properties)) {
        const property = self.properties.get(name);
        if (!property) throw new Error(`Missing constraint property: ${name}`);
        Reflect.set(result, name, property.serialize);
      }
      return result as ConstraintData;
    }
  }))
  .actions((self) => {
    const setProperties = (data: object, requireAll: boolean) => {
      for (const name of Object.keys(self.def.properties)) {
        if (!Object.hasOwn(data, name)) {
          if (requireAll) throw new Error(`Missing constraint property: ${name}`);
          continue;
        }
        const property = self.getProperty(name);
        const value: unknown = Reflect.get(data, name);
        if (typeof value !== "object" || value === null) {
          throw new Error(`Invalid constraint property: ${name}`);
        }
        applySnapshot(property, {
          ...value,
          kind: property.kind
        } as SnapshotIn<typeof ExpressionStore>);
      }
    };
    return {
      deserialize(data: ConstraintData) {
        if (data.type !== self.type) throw new Error("Constraint type changed");
        setProperties(data, true);
      },
      deserPartial(data: Partial<ConstraintDataTypeMap[ConstraintKey]>) {
        setProperties(data, false);
      }
    };
  });

export type IConstraintDataStore<K extends ConstraintKey> = Instance<
  typeof ConstraintDataStore
> & { type: K };

export const ConstraintDataObjects = Object.fromEntries(
  Object.keys(ConstraintDefinitions).map((type) => [
    type,
    ConstraintDataStore.named(type)
  ])
) as { [K in ConstraintKey]: typeof ConstraintDataStore };

export function defineCreateConstraintData<K extends ConstraintKey>(
  key: K,
  def: ConstraintDefinition<K>
): (data: Partial<ConstraintDataTypeMap[K]>) => IConstraintDataStore<K> {
  return (data) => {
    const properties: Record<string, SnapshotIn<typeof ExpressionStore>> = {};
    for (const [name, property] of Object.entries(def.properties) as [
      string,
      ConstraintPropertyDefinition<ConstraintPropertyType>
    ][]) {
      const supplied = data[name as keyof ConstraintDataTypeMap[K]];
      properties[name] = {
        ...(supplied ?? property.defaultVal),
        kind: property.kind
      } as SnapshotIn<typeof ExpressionStore>;
    }
    return ConstraintDataObjects[key].create({
      type: key,
      properties
    }) as IConstraintDataStore<K>;
  };
}
