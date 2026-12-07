export function connect() {
	return { call: (o, m, a) => (o == 'network.interface.voice' ? { up: true,
		'ipv4-address': [ { address: '10.11.4.9', mask: 17 } ], 'dns-server': [ '192.168.163.14' ] } : null) };
};
