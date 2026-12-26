import type { Robot } from "./robot";
import { me } from "./triton";

export const ControlForm = ({ robot }: { robot: Robot }) => (
  <div className="control">
    {robot.isMine ? (
      <button disabled={robot.isChangingControl} onClick={() => void robot.giveUpControl()}>
        Give up control
      </button>
    ) : (
      <form
        onSubmit={(event) => {
          event.preventDefault();
          void robot.takeControl(String(new FormData(event.currentTarget).get("name")));
        }}
      >
        <label>
          Your name in the robot's authority file{" "}
          <input name="name" defaultValue={me.name} required maxLength={64} pattern="[A-Za-z0-9_\-]+" />
        </label>
        <button disabled={robot.isChangingControl}>Take control</button>
      </form>
    )}
    {robot.controlTrouble && (
      <p className="alarm" role="alert">
        {robot.controlTrouble}
      </p>
    )}
  </div>
);
