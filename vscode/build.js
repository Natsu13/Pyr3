// Creates pyr3.vsix without any dependencies. Prelude and modules are added to it, so completion works also outside of this repository.
'use strict';

const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

const info = require('./package.json');
const library = path.join(__dirname, '..', 'library');

const files = [];
const add = (name, data) => files.push({ name: Buffer.from(name), data: Buffer.from(data) });
const add_file = (name, file) => add(name, fs.readFileSync(file));
const add_folder = (name, folder) => { for (const file of fs.readdirSync(folder)) add_file(`${name}/${file}`, path.join(folder, file)); };

add('[Content_Types].xml', `<?xml version="1.0" encoding="utf-8"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension=".json" ContentType="application/json"/><Default Extension=".vsixmanifest" ContentType="text/xml"/><Default Extension=".js" ContentType="application/javascript"/><Default Extension=".md" ContentType="text/markdown"/><Default Extension=".pyr" ContentType="text/plain"/></Types>`);
add('extension.vsixmanifest', `<?xml version="1.0" encoding="utf-8"?>
<PackageManifest Version="2.0.0" xmlns="http://schemas.microsoft.com/developer/vsx-schema/2011">
	<Metadata>
		<Identity Language="en-US" Id="${info.name}" Version="${info.version}" Publisher="${info.publisher}"/>
		<DisplayName>${info.displayName}</DisplayName>
		<Description xml:space="preserve">${info.description}</Description>
		<Categories>${info.categories.join(',')}</Categories>
		<Properties><Property Id="Microsoft.VisualStudio.Code.Engine" Value="${info.engines.vscode}"/></Properties>
	</Metadata>
	<Installation><InstallationTarget Id="Microsoft.VisualStudio.Code"/></Installation>
	<Dependencies/>
	<Assets><Asset Type="Microsoft.VisualStudio.Code.Manifest" Path="extension/package.json" Addressable="true"/></Assets>
</PackageManifest>`);
for (const file of ['package.json', 'language-configuration.json', 'README.md']) add_file(`extension/${file}`, path.join(__dirname, file));
add_folder('extension/src', path.join(__dirname, 'src'));
add_folder('extension/syntaxes', path.join(__dirname, 'syntaxes'));
add_file('extension/std/prelude.pyr', path.join(library, 'prelude.pyr'));
add_folder('extension/std/modules', path.join(library, 'modules'));

// ---------------------------------------- zip
const table = Array.from({ length: 256 }, (_, n) => {
	for (let k = 0; k < 8; k++) n = n & 1 ? 0xEDB88320 ^ (n >>> 1) : n >>> 1;
	return n >>> 0;
});
const crc32 = (data) => {
	let crc = 0xFFFFFFFF;
	for (const byte of data) crc = table[(crc ^ byte) & 0xFF] ^ (crc >>> 8);
	return (crc ^ 0xFFFFFFFF) >>> 0;
};

const parts = [], directory = [];
let offset = 0;
for (const { name, data } of files) {
	const packed = zlib.deflateRawSync(data);
	const common = Buffer.alloc(26);	// the same part of both headers
	common.writeUInt16LE(20, 0);
	common.writeUInt16LE(0x800, 2);		// UTF-8 names
	common.writeUInt16LE(8, 4);			// deflate
	common.writeUInt16LE(0x21, 8);		// 1. 1. 1980
	common.writeUInt32LE(crc32(data), 10);
	common.writeUInt32LE(packed.length, 14);
	common.writeUInt32LE(data.length, 18);
	common.writeUInt16LE(name.length, 22);

	const place = Buffer.alloc(14);
	place.writeUInt32LE(offset, 10);
	directory.push(Buffer.from([0x50, 0x4B, 1, 2, 20, 0]), common, place, name);
	parts.push(Buffer.from([0x50, 0x4B, 3, 4]), common, name, packed);
	offset += 30 + name.length + packed.length;
}
const list = Buffer.concat(directory);
const end = Buffer.alloc(22);
end.writeUInt32LE(0x06054B50, 0);
end.writeUInt16LE(files.length, 8);
end.writeUInt16LE(files.length, 10);
end.writeUInt32LE(list.length, 12);
end.writeUInt32LE(offset, 16);

const output = path.join(__dirname, 'pyr3.vsix');
fs.writeFileSync(output, Buffer.concat([...parts, list, end]));
console.log(`${output} (${files.length} files)`);
