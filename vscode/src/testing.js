// Tests in VS Code: button next to #test, list of all tests and window with the error in the code
'use strict';

const vscode = require('vscode');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { spawn, execFile } = require('child_process');
const { Analyzer } = require('./analyzer');
const { find_tests, find_compiler, find_error, LogReader } = require('./tests');

const EXCLUDED = '**/node_modules/**';

function register(context) {
	const controller = vscode.tests.createTestController('pyr3', 'Pyr3');
	context.subscriptions.push(controller);

	const is_ours = (document) => document.uri.scheme === 'file' && document.languageId === 'pyr3';

	// Items for tests in one file, text is what is there now
	function update(uri, text) {
		const id = uri.toString();
		const doc = /#\s*test\b/.test(text) ? new Analyzer(text, uri.fsPath) : null;
		const tests = doc ? find_tests(doc) : [];
		if (tests.length === 0) { controller.items.delete(id); return; }

		let file = controller.items.get(id);
		if (!file) {
			file = controller.createTestItem(id, path.basename(uri.fsPath), uri);
			file.description = path.dirname(vscode.workspace.asRelativePath(uri, false)).replace(/^\.$/, '');
			controller.items.add(file);
		}
		const starts = [0];
		for (let i = doc.text.indexOf('\n'); i !== -1; i = doc.text.indexOf('\n', i + 1)) starts.push(i + 1);
		const position = (offset) => {
			let low = 0, high = starts.length - 1;
			while (low < high) {
				const middle = (low + high + 1) >> 1;
				if (starts[middle] <= offset) low = middle; else high = middle - 1;
			}
			return new vscode.Position(low, offset - starts[low]);
		};
		const items = new Map();
		for (const test of tests) {
			if (items.has(test.name)) continue;		// the compiler reports it
			const item = file.children.get(test.name) || controller.createTestItem(test.name, test.name, uri);
			item.range = new vscode.Range(position(test.start), position(test.end));
			items.set(test.name, item);
		}
		file.children.replace([...items.values()]);
	}

	async function update_file(uri) {
		const opened = vscode.workspace.textDocuments.find((it) => it.uri.toString() === uri.toString());
		if (opened) { update(uri, opened.getText()); return; }
		try { update(uri, await fs.promises.readFile(uri.fsPath, 'utf8')); } catch { controller.items.delete(uri.toString()); }
	}

	const timers = new Map();	// tests are searched when nobody writes for a while
	const later = (document) => {
		if (!is_ours(document)) return;
		const id = document.uri.toString();
		clearTimeout(timers.get(id));
		timers.set(id, setTimeout(() => { timers.delete(id); update(document.uri, document.getText()); }, 300));
	};
	const find_all = async () => {
		for (const uri of await vscode.workspace.findFiles('**/*.pyr', EXCLUDED)) await update_file(uri);
	};
	controller.resolveHandler = async (item) => { if (!item) await find_all(); };
	controller.refreshHandler = find_all;

	const watcher = vscode.workspace.createFileSystemWatcher('**/*.pyr');
	context.subscriptions.push(
		watcher,
		watcher.onDidCreate(update_file),
		watcher.onDidChange(update_file),
		watcher.onDidDelete((uri) => controller.items.delete(uri.toString())),
		vscode.workspace.onDidOpenTextDocument(later),
		vscode.workspace.onDidChangeTextDocument((event) => later(event.document)),
		{ dispose() { for (const timer of timers.values()) clearTimeout(timer); } },
	);
	vscode.workspace.textDocuments.forEach(later);

	async function run_tests(request, token) {
		const run = controller.createTestRun(request);
		try {
			const excluded = new Set(request.exclude || []);
			const files = new Map();	// item of the file: its tests, empty means all of them
			const included = request.include || [...controller.items].map(([, it]) => it);
			for (const item of included) {
				if (excluded.has(item)) continue;
				const file = item.parent || item;
				if (!files.has(file)) files.set(file, new Set());
				for (const it of item.parent ? [item] : [...item.children].map(([, child]) => child)) if (!excluded.has(it)) files.get(file).add(it);
			}
			for (const items of files.values()) for (const it of items) run.enqueued(it);

			// The compiler reads files from the disk, also the imported ones
			for (const document of vscode.workspace.textDocuments) if (is_ours(document) && document.isDirty) await document.save();
			for (const [file, items] of files) {
				if (token.isCancellationRequested) break;
				if (items.size > 0) await run_file(run, file, items, token);
			}
		}
		finally { run.end(); }
	}

	const print = (run, text) => run.appendOutput(text.replace(/\r?\n/g, '\r\n'));

	// Window with the error, it's directly under the line where it is
	function make_message(file, item, lines, fallback) {
		const name = path.basename(file.uri.fsPath);
		const error = find_error(lines, name);
		const text = lines.join('\n').trim();
		const message = new vscode.TestMessage(error ? `${error.message}\n\n${text}` : text || fallback);
		message.location = new vscode.Location(file.uri, item.range || new vscode.Position(0, 0));
		if (!error || !error.file) return message;
		const position = new vscode.Position(Math.max(error.line, 0), Math.max(error.column, 0));
		const other = path.join(path.dirname(file.uri.fsPath), error.file);
		if (error.file === name) message.location = new vscode.Location(file.uri, position);
		else if (fs.existsSync(other)) message.location = new vscode.Location(vscode.Uri.file(other), position);
		return message;
	}

	function run_file(run, file, items, token) {
		const settings = vscode.workspace.getConfiguration('pyr3', file.uri);
		const source = file.uri.fsPath;
		const compiler = find_compiler(source, settings.get('compiler'), settings.get('path'));
		const fail_all = (left, lines, fallback) => { for (const it of left) run.errored(it, make_message(file, it, lines, fallback)); };
		if (!compiler) {
			const text = 'Pyr3.exe wasn\'t found, write path to it to setting pyr3.compiler';
			fail_all(items, [], text);
			vscode.window.showErrorMessage(text, 'Open settings').then((it) => { if (it) vscode.commands.executeCommand('workbench.action.openSettings', 'pyr3.compiler'); });
			return Promise.resolve();
		}

		const names = [...items].map((it) => it.id);
		const options = names.length === file.children.size ? ['--test'] : names.map((it) => '--test=' + it);
		const left = new Set(items);
		for (const it of items) run.started(it);
		print(run, `${path.basename(source)}\n`);

		return new Promise((resolve) => {
			const reader = new LogReader((test) => {
				const item = [...left].find((it) => it.id === test.name);
				if (!item) return;
				left.delete(item);
				if (test.is_ok) run.passed(item, test.time);
				else run.failed(item, make_message(file, item, test.details, 'Test failed'), test.time);
			});
			const is_windows = process.platform === 'win32';
			const child = spawn(compiler, [...options, source], { cwd: path.dirname(source), windowsHide: true, detached: !is_windows, stdio: ['ignore', 'pipe', 'pipe'] });
			// Tests are other processes under the compiler, all of them must end. Then nobody deletes the exe with tests
			const stop = token.onCancellationRequested(() => {
				const clean = () => fs.rm(path.join(os.tmpdir(), `pyr3-test-${child.pid}${is_windows ? '.exe' : ''}`), { force: true, maxRetries: 5 }, () => { });
				if (is_windows) execFile('taskkill', ['/PID', String(child.pid), '/T', '/F'], clean);
				else { try { process.kill(-child.pid, 'SIGKILL'); } catch { } clean(); }
			});
			child.stdout.setEncoding('utf8').on('data', (text) => { print(run, text); reader.add(text); });
			child.stderr.setEncoding('utf8').on('data', (text) => print(run, text));
			let is_ended = false;
			const end = (problem) => {
				if (is_ended) return;
				is_ended = true;
				stop.dispose();
				reader.end();
				if (token.isCancellationRequested) for (const it of left) run.skipped(it);
				else fail_all(left, problem ? [] : reader.others, problem || 'The compiler ended without result of this test');
				print(run, '\n');
				resolve();
			};
			child.on('error', (error) => end(`${compiler} can't be started: ${error.message}`));
			child.on('close', () => end(null));
		});
	}

	controller.createRunProfile('Run', vscode.TestRunProfileKind.Run, run_tests, true);
}

module.exports = { register };
