//Uses http_library.js made from http_library.pyr. The program waits for the answer, so the server is in other thread
import { Worker } from 'node:worker_threads';
import { download, both } from './http_library.js';

const server = new Worker(`
	const { parentPort } = require('worker_threads');
	const server = require('http').createServer((request, response) => {
		const parts = [];
		request.on('data', (it) => parts.push(it));
		request.on('end', () => {
			const text = Buffer.concat(parts);
			if (request.url === '/echo') { response.setHeader('Content-Type', request.headers['content-type'] || 'none'); response.setHeader('X-Answer', request.method + ' ' + text.length); response.end(text); }
			else if (request.url === '/small') { response.setHeader('Content-Type', 'text/plain'); response.end('Žluťoučký kůň'); }
			else if (request.url === '/name') { response.setHeader('X-Answer', request.headers['x-name']); response.end(Buffer.from(request.headers['x-name'], 'latin1')); }
			else if (request.url === '/bytes') response.end(Buffer.from(Array.from({ length: 256 * 4096 }, (_, i) => i & 255)));
			else if (request.url === '/moved') { response.writeHead(302, { Location: '/small' }); response.end(); }
			else if (request.url === '/around') { response.writeHead(302, { Location: '/around' }); response.end(); }
			else if (request.url === '/empty') { response.writeHead(204); response.end(); }
			else if (request.url === '/cut') { response.setHeader('Content-Length', '100'); response.write('part'); setTimeout(() => response.destroy(), 20); }
			else if (request.url !== '/late') { response.writeHead(404); response.end('Nothing'); }
		});
	});
	server.listen(0, '127.0.0.1', () => parentPort.postMessage(server.address().port));
`, { eval: true });
const port = await new Promise((resolve) => server.once('message', resolve));

//Port is different every time
const write = process.stdout.write.bind(process.stdout);
process.stdout.write = (bytes) => write(Buffer.from(bytes).toString().replaceAll(`:${port}`, ''));
const ask = (method, path, text = '', timeout = 10000, limit = 2000000) => console.log(download(method, `http://127.0.0.1:${port}${path}`, text, timeout, limit));

ask('GET', '/small');
ask('GET', '/name');
ask('GET', '/bytes');
ask('GET', '/bytes', '', 10000, 1000);
ask('GET', '/moved');
ask('GET', '/around');
ask('GET', '/other');
ask('GET', '/empty');
ask('HEAD', '/small');
ask('GET', '/echo', 'not sent');
ask('POST', '/echo', 'Příliš\0x');
ask('PUT', '/echo', 'x'.repeat(300000));
ask('DELETE', '/echo');
ask('GET', '/cut');
ask('GET', '/late', '', 300);
console.log(both(`http://127.0.0.1:${port}`));
await server.terminate();
