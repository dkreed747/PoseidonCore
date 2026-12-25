import { KeyRole, type KeySpec, type Value } from "./generated/poseidon/triton/v1/triton_pb";
import { age, toText, type Types } from "./value";

type Row = { spec: KeySpec; value?: Value; ageMs?: number };

const roleWords: Partial<Record<KeyRole, string>> = {
  [KeyRole.COMMAND]: "command",
  [KeyRole.MISSION]: "of the mission",
};

export function KeyTable({ rows, types, isOld }: { rows: Row[]; types: Types; isOld: boolean }) {
  return (
    <table className={isOld ? "old" : ""}>
      <thead>
        <tr>
          <th>Key</th>
          <th>Value</th>
          <th>Age</th>
        </tr>
      </thead>
      <tbody>
        {rows.map(({ spec, value, ageMs }) => (
          <tr key={spec.name} title={spec.description} className={value ? "" : "none"}>
            <th scope="row">
              {spec.name}
              {roleWords[spec.role] && <small> {roleWords[spec.role]}</small>}
            </th>
            <td>{value ? toText(value, spec.type, types) : "no value"}</td>
            <td>{ageMs !== undefined && age(ageMs)}</td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}
