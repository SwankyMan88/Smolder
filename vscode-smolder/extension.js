// Smolder for VS Code: the run, build and profile buttons.
// Plain JavaScript with no dependencies, so there is nothing to build
// or download.

const vscode = require('vscode');
const path = require('path');
const fs = require('fs');

// Find smolder.exe: the setting, then next to the file or in a folder
// above it, then in the workspace folders, then where install.bat puts
// it, then PATH.
function findCompiler(file) {
    const setting = vscode.workspace.getConfiguration('smolder').get('compilerPath');
    if (setting) return setting;

    let dir = path.dirname(file);
    while (true) {
        const exe = path.join(dir, 'smolder.exe');
        if (fs.existsSync(exe)) return exe;
        const up = path.dirname(dir);
        if (up === dir) break;
        dir = up;
    }
    for (const folder of vscode.workspace.workspaceFolders || []) {
        const exe = path.join(folder.uri.fsPath, 'smolder.exe');
        if (fs.existsSync(exe)) return exe;
    }
    if (process.env.LOCALAPPDATA) {
        const installed = path.join(process.env.LOCALAPPDATA, 'Programs', 'Smolder', 'smolder.exe');
        if (fs.existsSync(installed)) return installed;
    }
    return 'smolder.exe';
}

// Save the file, then compile it in the terminal panel: just build it
// (mode 'build'), run it ('run'), or run it with timing ('profile').
// Compiler errors show up in the Problems panel.
async function start(mode) {
    const editor = vscode.window.activeTextEditor;
    if (!editor || editor.document.languageId !== 'smolder') {
        vscode.window.showErrorMessage('Open a Smolder (.smd) file first.');
        return;
    }
    const doc = editor.document;
    if (doc.isUntitled) {
        vscode.window.showErrorMessage('Save the file as a .smd file first.');
        return;
    }
    if (doc.isDirty) await doc.save();

    const file = doc.fileName;
    const exe = findCompiler(file);
    const args = mode === 'build' ? [file] : mode === 'run' ? ['run', file] : ['run', '--profile', file];
    const folder = vscode.workspace.getWorkspaceFolder(doc.uri);
    const names = { build: 'Build ', run: 'Run ', profile: 'Profile ' };

    const task = new vscode.Task(
        { type: 'smolder', mode: mode, file: file },
        folder || vscode.TaskScope.Workspace,
        names[mode] + path.basename(file),
        'smolder',
        new vscode.ProcessExecution(exe, args, { cwd: path.dirname(file) }),
        '$smolder'
    );
    task.presentationOptions = {
        reveal: vscode.TaskRevealKind.Always,
        panel: vscode.TaskPanelKind.Shared,
        clear: true,
        focus: false,
        showReuseMessage: false
    };

    try {
        await vscode.tasks.executeTask(task);
    } catch (err) {
        vscode.window.showErrorMessage(
            'Could not start ' + exe + '. Set "smolder.compilerPath" in the settings. (' + err.message + ')');
    }
}

// ---- profiles ----
//
// 'smolder run --profile game.smd' writes game.profile:
//   smolder profile 1
//   ticks <CPU ticks for the whole run>
//   micros <microseconds for the whole run>
//   file|line|name|calls|self ticks|total ticks     (one per function)
// Each function's line then shows its time, and the slowest ones are
// highlighted.

let profile = null;   // { rows, msPerTick, totalMs, file }
let output = null;
let plainLook = null;
let hotLook = null;

function samePath(a, b) {
    return path.resolve(a).toLowerCase() === path.resolve(b).toLowerCase();
}

function readProfile(emFile) {
    const profFile = emFile.replace(/\.smd$/i, '') + '.profile';
    if (!fs.existsSync(profFile)) return null;
    const lines = fs.readFileSync(profFile, 'utf8').split(/\r?\n/);
    let ticks = 1, micros = 0;
    const rows = [];
    for (const line of lines) {
        if (line.startsWith('ticks ')) ticks = Math.max(1, Number(line.slice(6)));
        else if (line.startsWith('micros ')) micros = Number(line.slice(7));
        else {
            const f = line.split('|');
            if (f.length !== 6) continue;
            const row = { file: f[0], line: Number(f[1]), name: f[2], calls: Number(f[3]),
                          self: Number(f[4]), total: Number(f[5]) };
            if (row.calls > 0) rows.push(row);
        }
    }
    rows.sort((a, b) => b.self - a.self);
    return { rows, ticks, msPerTick: micros / 1000 / ticks, totalMs: micros / 1000, file: profFile };
}

function ms(x) {
    return x >= 100 ? x.toFixed(0) : x >= 1 ? x.toFixed(1) : x.toFixed(2);
}

// Show the profile next to each function in the open editors.
function decorate() {
    for (const editor of vscode.window.visibleTextEditors) {
        const plain = [], hot = [];
        if (profile) {
            profile.rows.forEach((row, rank) => {
                if (row.file.startsWith('<') || !samePath(row.file, editor.document.fileName)) return;
                if (row.line < 1 || row.line > editor.document.lineCount) return;
                const share = 100 * row.self / profile.ticks;
                const text = '   ' + ms(row.self * profile.msPerTick) + ' ms self (' +
                             share.toFixed(1) + '%) · ' + ms(row.total * profile.msPerTick) +
                             ' ms total · ' + row.calls + (row.calls === 1 ? ' call' : ' calls');
                const lineEnd = editor.document.lineAt(row.line - 1).range.end;
                const item = {
                    range: new vscode.Range(lineEnd, lineEnd),
                    renderOptions: { after: { contentText: text } }
                };
                // The three slowest functions that take a real share.
                if (rank < 3 && share >= 5) hot.push(item);
                else plain.push(item);
            });
        }
        editor.setDecorations(plainLook, plain);
        editor.setDecorations(hotLook, hot);
    }
}

// A table of every function, slowest first, in the Output panel.
function report() {
    output.clear();
    output.appendLine('Profile: ' + ms(profile.totalMs) + ' ms in all  (' + profile.file + ')');
    output.appendLine('');
    output.appendLine('   self ms   self %   total ms      calls  function');
    for (const row of profile.rows) {
        const where = path.basename(row.file) + ':' + row.line;
        output.appendLine(
            ms(row.self * profile.msPerTick).padStart(10) +
            (100 * row.self / profile.ticks).toFixed(1).padStart(8) + '%' +
            ms(row.total * profile.msPerTick).padStart(11) +
            String(row.calls).padStart(11) + '  ' + row.name + '  (' + where + ')');
    }
    output.appendLine('');
    output.appendLine('self: time in the function itself. total: with everything it calls.');
    output.appendLine('(DLL) lines are calls into a DLL; in a raylib game, end_drawing');
    output.appendLine('includes waiting for the next frame.');
}

function profileFinished(file) {
    const p = readProfile(file);
    if (!p) {
        vscode.window.showWarningMessage('No profile was written: the program did not finish normally.');
        return;
    }
    profile = p;
    decorate();
    report();
    output.show(true);
}

function clearProfile() {
    profile = null;
    decorate();
}

function activate(context) {
    output = vscode.window.createOutputChannel('Smolder Profile');
    plainLook = vscode.window.createTextEditorDecorationType({
        after: { color: new vscode.ThemeColor('editorCodeLens.foreground'), fontStyle: 'italic' }
    });
    hotLook = vscode.window.createTextEditorDecorationType({
        isWholeLine: true,
        backgroundColor: 'rgba(255, 110, 30, 0.13)',
        overviewRulerColor: 'rgba(255, 110, 30, 0.8)',
        overviewRulerLane: vscode.OverviewRulerLane.Right,
        after: { color: '#ff8a3d', fontWeight: 'bold' }
    });

    context.subscriptions.push(
        output, plainLook, hotLook,
        vscode.commands.registerCommand('smolder.run', () => start('run')),
        vscode.commands.registerCommand('smolder.build', () => start('build')),
        vscode.commands.registerCommand('smolder.profile', () => start('profile')),
        vscode.commands.registerCommand('smolder.clearProfile', clearProfile),
        vscode.tasks.onDidEndTaskProcess(e => {
            const def = e.execution.task.definition;
            if (def.type === 'smolder' && def.mode === 'profile') profileFinished(def.file);
        }),
        vscode.window.onDidChangeVisibleTextEditors(decorate),
        // Editing a file moves its lines, so its timings would be wrong.
        vscode.workspace.onDidChangeTextDocument(e => {
            if (!profile || e.contentChanges.length === 0) return;
            if (profile.rows.some(r => !r.file.startsWith('<') && samePath(r.file, e.document.fileName))) {
                profile.rows = profile.rows.filter(r => r.file.startsWith('<') || !samePath(r.file, e.document.fileName));
                decorate();
            }
        })
    );
}

function deactivate() {}

module.exports = { activate, deactivate };
