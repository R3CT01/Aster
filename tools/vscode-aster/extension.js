// Diagnostics for .aster files: runs `aster check --json` and shows its errors and warnings in
// the editor. Syntax highlighting is the grammar in syntaxes/; this file only adds the squiggles.

const vscode = require('vscode');
const { execFile } = require('child_process');
const path = require('path');

let collection;
let output;
const running = new Map(); // file -> the check still running for it

function asterPath() {
    return vscode.workspace.getConfiguration('aster').get('cliPath') || 'aster';
}

function projectFolder(document) {
    const folder = vscode.workspace.getWorkspaceFolder(document.uri);
    return folder ? folder.uri.fsPath : path.dirname(document.uri.fsPath);
}

function severityOf(name) {
    if (name === 'error') return vscode.DiagnosticSeverity.Error;
    if (name === 'warning') return vscode.DiagnosticSeverity.Warning;
    return vscode.DiagnosticSeverity.Information;
}

function openUri(fsPath) {
    const target = path.resolve(fsPath);
    for (const document of vscode.workspace.textDocuments)
        if (path.resolve(document.uri.fsPath) === target) return document.uri;
    return null;
}

function publish(document, result) {
    const groups = new Map();
    const add = (file, diagnostic) => {
        const key = path.resolve(file);
        if (!groups.has(key)) groups.set(key, []);
        groups.get(key).push(diagnostic);
    };
    for (const entry of result.diagnostics || []) {
        const line = Math.max(entry.line - 1, 0); // the CLI counts from 1
        const diagnostic = new vscode.Diagnostic(new vscode.Range(line, 0, line, 1000), entry.message,
                                                 severityOf(entry.severity));
        diagnostic.source = 'aster';
        add(entry.file || document.uri.fsPath, diagnostic);
    }
    // The checked file always gets its (possibly empty) list; included modules only when open.
    collection.set(document.uri, groups.get(path.resolve(document.uri.fsPath)) || []);
    groups.delete(path.resolve(document.uri.fsPath));
    for (const [file, diagnostics] of groups) {
        const uri = openUri(file);
        if (uri) collection.set(uri, diagnostics);
    }
}

function check(document) {
    if (document.languageId !== 'aster') return;
    const file = document.uri.fsPath;
    const previous = running.get(file);
    if (previous) previous.kill();
    const executable = asterPath();
    const child = execFile(executable, ['check', '--json', file], {
        cwd: projectFolder(document),
        windowsHide: true,
        maxBuffer: 4 * 1024 * 1024,
    }, (error, stdout, stderr) => {
        running.delete(file);
        // `check` exits 1 when the script has errors; only a failed run is a real failure.
        if (error && error.code === 'ENOENT') {
            output.appendLine(`Could not run '${executable}'. Set cliPath to the Aster command line (aster.exe).`);
            return;
        }
        let result;
        try {
            result = JSON.parse(stdout);
        } catch {
            if (stderr) output.appendLine(stderr.trim());
            return;
        }
        publish(document, result);
    });
    running.set(file, child);
}

function checkOpenDocuments() {
    for (const document of vscode.workspace.textDocuments) check(document);
}

function activate(context) {
    collection = vscode.languages.createDiagnosticCollection('aster');
    output = vscode.window.createOutputChannel('Aster');
    context.subscriptions.push(collection, output);
    context.subscriptions.push(vscode.workspace.onDidOpenTextDocument(check));
    context.subscriptions.push(vscode.workspace.onDidSaveTextDocument(check));
    context.subscriptions.push(vscode.workspace.onDidCloseTextDocument(document => collection.delete(document.uri)));
    context.subscriptions.push(vscode.workspace.onDidChangeConfiguration(event => {
        if (event.affectsConfiguration('aster.cliPath')) checkOpenDocuments();
    }));
    checkOpenDocuments();
}

function deactivate() {
    for (const child of running.values()) child.kill();
    running.clear();
}

module.exports = { activate, deactivate };
