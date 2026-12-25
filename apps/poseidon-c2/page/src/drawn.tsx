import { Component, type ReactNode } from "react";

export class Drawn extends Component<{ children: ReactNode }, { trouble?: string }> {
  override state: { trouble?: string } = {};
  static getDerivedStateFromError = (error: unknown) => ({ trouble: String(error) });
  override render() {
    if (this.state.trouble === undefined) return this.props.children;
    return <p className="alarm empty">This part of the page cannot be shown: {this.state.trouble}. Stop still works.</p>;
  }
}
