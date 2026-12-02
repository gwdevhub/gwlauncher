// The mod list beside the editor's fields. Plugin-folder files are listed read-only while the account uses them.

import { useEffect, useState } from 'react';
import { call } from '../bridge';
import { Button } from './Button';
import { Check } from './Check';
import { DLL, fileName, isDll } from '../utils/format';
import type { AccountDraft, ModDraft, ModUpdate } from '../types';

export function ModsPane({ draft, update }: { draft: AccountDraft; update: (patch: Partial<AccountDraft>) => void }) {
    const [plugins, setPlugins] = useState<ModDraft[]>([]);
    const [picked, setPicked] = useState<Set<string>>(new Set());
    const [message, setMessage] = useState('');
    // The newest release of each listed file that has one, by its path.
    const [updates, setUpdates] = useState<Record<string, ModUpdate>>({});
    // The gMod.dll row shown for texmods. It's displayed, not saved with the account.
    const [gmodRow, setGmodRow] = useState<ModDraft | null>(null);
    // The problem each listed file has on this computer, by its path. A row that's missing or invalid shows it below its name.
    const [problems, setProblems] = useState<Record<string, string>>({});

    // Plugin-folder files depend on the game's folder and on whether the account uses them.
    useEffect(() => {
        if (!draft.usePluginFolderMods) {
            setPlugins([]);
            return;
        }
        call<ModDraft[]>('pluginFiles', draft).then(setPlugins);
        // Only the switch and the path change which files are listed.
        // eslint-disable-next-line react-hooks/exhaustive-deps
    }, [draft.usePluginFolderMods, draft.gwPath]);

    const replaceMod = async (mod: ModDraft, next: ModDraft) => {
        update({ mods: draft.mods.map(existing => (existing === mod ? next : existing)) });
    };

    const togglePick = (mod: ModDraft) => {
        const next = new Set(picked);
        next.has(mod.fileName) ? next.delete(mod.fileName) : next.add(mod.fileName);
        setPicked(next);
    };

    const rows = [...draft.mods, ...plugins];
    // The gMod.dll row the backend works out for the draft, shown while a texmod needs it.
    const autoRows = gmodRow ? [gmodRow] : [];
    // While a texmod is active gMod.dll is needed, so its row stays ticked. The launch loads it the same way.
    const texmodActive = rows.some(mod => mod.type !== DLL && mod.active);
    const lockedOn = (mod: ModDraft) => texmodActive && fileName(mod.fileName).toLowerCase() === 'gmod.dll';
    const listed = [...rows.map(mod => ({ mod, auto: false })), ...autoRows.map(mod => ({ mod, auto: true }))];
    const rowNames = listed.map(({ mod }) => mod.fileName);
    const problemOf = (mod: ModDraft) => problems[mod.fileName] ?? mod.problem;

    // The gMod.dll row is asked for again too, since its file may have appeared since the row was made.
    const checkUpdates = (names: string[]) => {
        call<ModUpdate[]>('modUpdates', names)
            .then(found => setUpdates(Object.fromEntries(found.map(item => [item.path, item]))))
            .catch(() => setUpdates({}));
        call<ModDraft | null>('gmodRow', draft).then(setGmodRow);
    };

    // Checked when the listed files change, and compared by name so a re-rendered row doesn't ask again.
    useEffect(() => {
        checkUpdates(rowNames);
        // eslint-disable-next-line react-hooks/exhaustive-deps
    }, [rowNames.join('\n')]);

    // The backend works out the gMod.dll row from the draft, so it's asked again when the draft's mods, plugin switch or game folder change.
    const gmodKey = JSON.stringify([draft.mods, draft.usePluginFolderMods, draft.gwPath]);
    useEffect(() => {
        let live = true;
        call<ModDraft | null>('gmodRow', draft).then(row => {
            if (live) {
                setGmodRow(row);
            }
        });
        return () => {
            live = false;
        };
        // The draft is only sent when its key changes.
        // eslint-disable-next-line react-hooks/exhaustive-deps
    }, [gmodKey]);

    // Every listed file is checked for existence and validity, as the gMod.dll row is. Only the files and their kinds change the result.
    const problemKey = JSON.stringify(listed.map(({ mod }) => [mod.fileName, mod.type]));
    useEffect(() => {
        let live = true;
        Promise.all(listed.map(({ mod }) => call<ModDraft>('refreshMod', mod).catch(() => null))).then(checked => {
            if (!live) return;
            const next: Record<string, string> = {};
            checked.forEach((row, i) => {
                if (row) next[listed[i].mod.fileName] = row.problem;
            });
            setProblems(next);
        });
        return () => {
            live = false;
        };
        // The check reads the files the key names, so the rest of the list isn't needed.
        // eslint-disable-next-line react-hooks/exhaustive-deps
    }, [problemKey]);

    return (
        <div className="pane mods flex min-w-0 flex-1 flex-col gap-2.5 overflow-auto" id="mods-pane">
            <h2 className="m-0 text-sm">Mods</h2>
            <Check
                label="Use plugin folder mods"
                checked={draft.usePluginFolderMods}
                onChange={e => update({ usePluginFolderMods: e.target.checked })}
            />
            <ul className="mods m-0 min-h-0 flex-1 list-none overflow-auto rounded border border-border p-0">
                {listed.map(({ mod, auto }, i) => (
                    <li
                        key={`${mod.fileName}-${i}`}
                        title={mod.fileName}
                        className={`mod-row grid grid-cols-[auto_1fr_auto] gap-2 border-b border-row-line px-2 py-1.5 ${!auto && picked.has(mod.fileName) ? 'selected' : ''}`}
                        onClick={() => {
                            if (!mod.readOnly && !auto) {
                                togglePick(mod);
                            }
                        }}
                    >
                        <input
                            type="checkbox"
                            checked={auto || lockedOn(mod) || mod.active}
                            disabled={mod.readOnly || auto || lockedOn(mod)}
                            onClick={e => e.stopPropagation()}
                            onChange={e => replaceMod(mod, { ...mod, active: e.target.checked })}
                        />
                        <div>
                            <div className={problemOf(mod) ? 'problem opacity-55' : undefined}>
                                <div>{`${fileName(mod.fileName)}  [${mod.type === DLL ? 'DLL' : 'Texmod'}]`}</div>
                                {auto && <div className="note">Added because a texmod is active</div>}
                                {!auto && lockedOn(mod) && <div className="note">Needed while a texmod is active</div>}
                                {mod.readOnly && <div className="note">From plugins folder (read-only)</div>}
                                {mod.readOnly && /\.lnk$/i.test(mod.fileName) && (
                                    <div className="note">{`Shortcut to: ${mod.target ?? 'unknown'}`}</div>
                                )}
                                {updates[mod.fileName]?.needs_update && !updates[mod.fileName].installed && (
                                    <div className="note">{`Not installed. Latest: ${updates[mod.fileName].tag}`}</div>
                                )}
                                {updates[mod.fileName]?.needs_update && updates[mod.fileName].installed && (
                                    <div className="note">{`Update available: ${updates[mod.fileName].tag}`}</div>
                                )}
                            </div>
                            {problemOf(mod) && <div className="note error">{problemOf(mod)}</div>}
                        </div>
                        <div>
                            {mod.canResolve && (
                                <Button
                                    className="small"
                                    onClick={async e => {
                                        e.stopPropagation();
                                        await call('resolveMod', mod);
                                        if (!mod.readOnly) {
                                            replaceMod(mod, await call<ModDraft>('refreshMod', mod));
                                        }
                                    }}
                                >
                                    Resolve…
                                </Button>
                            )}
                            {updates[mod.fileName]?.needs_update && (
                                <Button
                                    className="small"
                                    onClick={async e => {
                                        e.stopPropagation();
                                        if (await call<boolean>('updateMod', mod.fileName)) {
                                            checkUpdates(rowNames);
                                        }
                                    }}
                                >
                                    {updates[mod.fileName].installed ? 'Update' : 'Install'}
                                </Button>
                            )}
                            {updates[mod.fileName] && !updates[mod.fileName].needs_update && (
                                <div className="note">Up to date</div>
                            )}
                        </div>
                    </li>
                ))}
            </ul>
            {message && <p className="error">{message}</p>}
            <div className="buttons mt-auto flex justify-end gap-2 pt-1.5">
                <Button
                    onClick={async () => {
                        const path = await call<string | null>('pickFile', 'Add mod', true, draft.gwPath || null);
                        if (!path || draft.mods.some(mod => mod.fileName === path)) {
                            return;
                        }
                        const added = await call<ModDraft>('refreshMod', {
                            fileName: path,
                            type: isDll(path) ? DLL : 0,
                            active: true,
                            linuxPath: '',
                            target: null,
                            readOnly: false,
                            problem: '',
                            canLocate: false,
                            canResolve: false,
                        });
                        update({ mods: [...draft.mods, added] });
                    }}
                >
                    Add...
                </Button>
                <Button
                    onClick={() => {
                        if (picked.size === 0) {
                            setMessage('Select account mods to remove. Manage shared mods in the plugins folder.');
                            return;
                        }
                        update({ mods: draft.mods.filter(mod => !picked.has(mod.fileName)) });
                        setPicked(new Set());
                        setMessage('');
                    }}
                >
                    Remove Selected
                </Button>
            </div>
        </div>
    );
}
