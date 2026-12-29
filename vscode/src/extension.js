'use strict';

const vscode = require('vscode');
const fs = require('fs');
const path = require('path');
const { Completer } = require('./completer');
const testing = require('./testing');

const Kind = vscode.CompletionItemKind;
const KINDS = {
	procedure: Kind.Function, variable: Kind.Variable, constant: Kind.Constant, param: Kind.Constant, type: Kind.Struct, generic: Kind.TypeParameter,
	module: Kind.Module, program: Kind.Module, member: Kind.Field, enum_member: Kind.EnumMember, basic_type: Kind.Keyword, keyword: Kind.Keyword,
	directive: Kind.Keyword, file: Kind.File, folder: Kind.Folder,
};

// Opened files are read from the editor, because they can have unsaved changes
function read(file) {
	const key = file.toLowerCase();
	const opened = vscode.workspace.textDocuments.find((it) => it.uri.scheme === 'file' && path.normalize(it.uri.fsPath).toLowerCase() === key);
	if (opened) return { text: opened.getText(), version: 'editor' + opened.version };
	try {
		const { mtimeMs, size } = fs.statSync(file);
		return { get text() { return fs.readFileSync(file, 'utf8'); }, version: `${mtimeMs}:${size}` };
	} catch { return null; }
}

function to_item(it, has_parenthesis) {
	const item = new vscode.CompletionItem({ label: it.name, description: it.kind === 'procedure' ? undefined : it.detail || undefined }, it.detail === 'enum' ? Kind.Enum : KINDS[it.kind]);
	item.sortText = it.order + it.name;
	if (it.full) item.detail = it.full;
	else if (it.detail) item.detail = it.kind === 'procedure' ? `${it.name} :: ${it.detail}${it.overloads ? ` (+${it.overloads})` : ''}` : it.detail;
	if (it.doc) item.documentation = new vscode.MarkdownString(it.doc.replace(/\n/g, '  \n'));
	if (it.snippet) item.insertText = new vscode.SnippetString(it.snippet);
	else if (it.kind === 'procedure' && !has_parenthesis) {
		item.insertText = new vscode.SnippetString(it.has_params ? `${it.name}($0)` : `${it.name}()$0`);
		if (it.has_params) item.command = { command: 'editor.action.triggerParameterHints', title: '' };
	}
	return item;
}

function activate(context) {
	const host = {
		read,
		bundled: path.join(context.extensionPath, 'std'),
		get folder() { return vscode.workspace.getConfiguration('pyr3').get('path'); },
	};
	const completer = new Completer(host);
	const selector = { language: 'pyr3', scheme: 'file' };

	context.subscriptions.push(
		vscode.languages.registerCompletionItemProvider(selector, {
			provideCompletionItems(document, position) {
				const behind = document.lineAt(position.line).text.slice(position.character);
				return completer.complete(document.uri.fsPath, document.offsetAt(position)).map((it) => to_item(it, /^\w*\s*\(/.test(behind)));
			},
		}, '.', '#', '"', '/'),

		vscode.languages.registerHoverProvider(selector, {
			provideHover(document, position) {
				const found = completer.hover(document.uri.fsPath, document.offsetAt(position));
				if (!found) return null;
				const texts = found.parts.map((it) => {
					const text = new vscode.MarkdownString().appendCodeblock(it.code, it.language || 'pyr3');
					return it.doc ? text.appendText(it.doc) : text;
				});
				return new vscode.Hover(texts, new vscode.Range(document.positionAt(found.start), document.positionAt(found.end)));
			},
		}),

		vscode.languages.registerDefinitionProvider(selector, {
			provideDefinition(document, position) {
				return completer.definition(document.uri.fsPath, document.offsetAt(position))
					.map((it) => new vscode.Location(vscode.Uri.file(it.path), new vscode.Position(it.line, it.column)));
			},
		}),

		vscode.languages.registerSignatureHelpProvider(selector, {
			provideSignatureHelp(document, position) {
				const found = completer.signature(document.uri.fsPath, document.offsetAt(position));
				if (!found) return null;
				const help = new vscode.SignatureHelp();
				help.signatures = found.signatures.map((it) => {
					const signature = new vscode.SignatureInformation(it.label, it.doc);
					let from = it.label.indexOf('(');
					signature.parameters = it.params.map((param) => {
						const start = it.label.indexOf(param, from);
						from = start + param.length;
						return new vscode.ParameterInformation([start, from]);
					});
					return signature;
				});
				help.activeSignature = found.active;
				help.activeParameter = found.argument;
				return help;
			},
		}, '(', ','),
	);
	testing.register(context);
}

module.exports = { activate };
