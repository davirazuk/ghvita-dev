#!/usr/bin/env python3
"""tools/phone_page.html, the page a phone plays on, into src/phone_page.inc"""
import os
G = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
h = open(G + '/tools/phone_page.html').read().rstrip('\n')
open(G + '/src/phone_page.inc', 'w').write('// tools/phone_page.html as it is (tools/phone_page.py makes this)\nstatic const char phone_page[] =\n'
    + ''.join('    "%s\\n"\n' % l.replace('\\', '\\\\').replace('"', '\\"') for l in h.split('\n')) + '    ;\n')
