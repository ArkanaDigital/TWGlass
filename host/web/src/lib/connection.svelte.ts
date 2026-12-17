// The little the layout needs to know about the connection (the firmware warning on every
// page); app.svelte.ts and the demo set it. `enforcing`: selinux.ts `stayedEnforcing` for goggles
// whose ADB connection could not make SELinux permissive, else null.
import type { FirmwareInfo } from "#core/contract.ts";

export const connection = $state<{ connected: boolean; fw: FirmwareInfo | null; enforcing: string | null }>({ connected: false, fw: null, enforcing: null });

// Only one model is mounted. N3 and G2 share the header and reload guard.
export const standaloneSession = $state({ connected: false, running: false, busy: false });
