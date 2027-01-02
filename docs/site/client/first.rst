A first client in Python
========================

A Core is commanded over its API, called Triton: Protobuf messages, carried by `Zenoh
<https://zenoh.io>`_. This client is one Python file. It lists the missions, starts one, follows it to
its end, and stops it. :doc:`cpp` is the same in C++. CI follows this page, with the files in
``demo/client``.

Serve a Core
------------

.. include:: /clone.inc

You also need Python 3.10 or newer. From the clone's root, start a Core with one mission in its library,
on port 7447. The last command waits until the Core answers, and lists ``first``:

.. literalinclude:: ../../../demo/client/run.sh
   :language: sh
   :start-after: # docs: serve
   :end-before: # docs: end serve

Set up
------

Make a folder for the client, beside the clone, and install Zenoh and the Protobuf compiler:

.. literalinclude:: ../../../demo/client/run.sh
   :language: sh
   :start-after: # docs: install
   :end-before: # docs: end install

Make the Python module of Triton's messages, from the one file that defines them:

.. literalinclude:: ../../../demo/client/run.sh
   :language: sh
   :start-after: # docs: generate
   :end-before: # docs: end generate

The client
----------

``client.py``:

.. literalinclude:: ../../../demo/client/client.py
   :language: python

Fly a mission
-------------

List the missions, each with the first digits of its hash:

.. literalinclude:: ../../../demo/client/run.sh
   :language: sh
   :start-after: # docs: missions
   :end-before: # docs: end missions

Start one. It takes a little over a minute:

.. literalinclude:: ../../../demo/client/run.sh
   :language: sh
   :start-after: # docs: start
   :end-before: # docs: end start

It prints this. Your library ID can be another number:

.. literalinclude:: ../../../demo/client/flight.txt
   :language: text

- Node 1 is the mission's ``Sequence``, and 2 and 3 are its two ``GlobalMoveToWaypoint``.
- A number in front is the event's place in all that happened since the Core started.
- The two lines without a number are how the nodes stood when the client asked, right after the start.
  They cover events 3 and 4, so the client does not print those again: no event was lost.
- Event 1 is the client taking control, without which a Core starts nothing. Who holds control and asks
  for nothing for ten seconds can lose it to another operator, so the client sends ``authority/renew``
  with every summary, one a second. If a supervisor takes control just then, the Core refuses that and
  the client ends. The mission flies on.

Start it again, and stop it from a second terminal, in the same folder, after
``. .venv/bin/activate``. The first terminal then ends with ``MISSION_STATE_STOPPED``. Ctrl-C there ends
only the client: the mission flies on.

.. literalinclude:: ../../../demo/client/run.sh
   :language: sh
   :start-after: # docs: stop
   :end-before: # docs: end stop

When you are done, stop the Core:

.. literalinclude:: ../../../demo/client/run.sh
   :language: sh
   :start-after: # docs: down
   :end-before: # docs: end down

How a request works
-------------------

.. literalinclude:: ../../../demo/client/client.py
   :language: python
   :pyobject: ask

- **The key** is ``poseidon/<Core's ID>/v1/<operation>``. Each request message carries the name of its
  operation, so the client writes none by hand. :doc:`reference` lists them.
- **The header** is the same for every operation: :ref:`RequestHeader <triton-requestheader>`. The
  ``principal`` says who asks: a name in the Core's authority file, here
  ``deploy/config/authority.yaml``. Without one a client may read and stop. Give every client a name of
  its own, for control is held under it. The demo's Core believes any name. Others want a proof:
  :ref:`prove-a-name`.
- **The result code** is in every reply. All but ``RESULT_CODE_OK`` are refusals, and ``message`` says
  why: :ref:`ResultCode <triton-resultcode>`.
- **A retry sends the same request ID.** If only the reply was lost, the Core sends that reply again
  and does not do the work twice. Only a stop is done every time it comes. A new request needs a new ID.
- **No answer** after the last try does not mean that nothing happened. Ask ``execution/state``.

The Core's ID comes from ``catalog/identity``, the one operation to ask with a ``*``:

.. literalinclude:: ../../../demo/client/client.py
   :language: python
   :pyobject: find_core

A Core that has just started answers this at once, and everything else only after its first tick. That is
soon, but a short timeout can miss it, so try again.

.. warning::

   Never put a ``*`` in the key of another operation. It can reach every Core that is connected, so a
   stop meant for one can stop them all. With several Cores, compare ``participant_name`` and choose.

.. _prove-a-name:

Prove a name
------------

A Core whose authority file has a ``key`` for a name takes commands from that name only with a proof. Make
the pair with ``poseidon key``, and ``pip install cryptography``. Sign every request, reads too, for only a proven one renews your lease:

.. code-block:: python

   import os

   from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

   HEX = os.environ["POSEIDON_SECRET"].removeprefix("secret-")
   SECRET = Ed25519PrivateKey.from_private_bytes(bytes.fromhex(HEX))


   def prove(key, request, challenge):
       """The bytes to send to that key: the request, and its proof at the end."""
       request.header.challenge = challenge
       said = request.SerializeToString()
       return said + b"\x0a\x42\x32\x40" + SECRET.sign(key.encode() + b"\0" + said)

In ``ask``, the payload is then ``prove(key, request, challenge)``.

- **The challenge** is in the header of a reply whenever yours is not the newest: keep it for the next
  request. The reply to ``catalog/identity`` brings the first one. One lasts at least 30 seconds.
- **The key** is the whole key you send to, with the Core's ID.
- ``RESULT_CODE_UNPROVEN`` with a challenge: sign the same request with that one, and send it again.
- **A stop** needs no proof. Without one its event names nobody.

How a stop works
----------------

.. literalinclude:: ../../../demo/client/client.py
   :language: python
   :pyobject: stop

A Core takes a stop from every client, always, also when another one holds control. It ends the
mission or the fallback tree. It is no emergency stop: that is the platform's.

How to follow a mission
-----------------------

.. literalinclude:: ../../../demo/client/client.py
   :language: python
   :pyobject: start

**Subscribe before the start**, or the first events are gone. ``status/*`` is two keys:

- ``status/events`` has every change. Its events are numbered from 1 since the Core started.
- ``status/summary`` comes every second, with the number of the newest event.

.. literalinclude:: ../../../demo/client/client.py
   :language: python
   :pyobject: follow

Catch up after a gap
--------------------

An event can be lost on a bad link. The numbers show it: a batch that does not begin with the next
number, or a summary that is ahead. Then ask ``execution/state``:

.. literalinclude:: ../../../demo/client/client.py
   :language: python
   :pyobject: catch_up

Its reply is the mission as every event up to ``latest_sequence`` left it. So of the events up to that
number, skip the node statuses: the reply has newer ones. Still read the faults, which are in no reply.
A client that joins late does the same, which is why ``follow`` begins with it.

``boot`` differs after a restart of the Core. Then the numbers begin again and the library IDs may have
changed, so begin again too.

.. _client-does-not-work:

When it does not work
---------------------

=================================  ==============================================================
It says                            Do
=================================  ==============================================================
``no Core on this machine``        Start the Core. For one elsewhere, change the address in
                                   ``connect``
``no saved mission is 'first'``    Copy it to ``deploy/trees/``, and restart the Core
``RESULT_CODE_BUSY``               Another mission flies: stop it first. Or too many requests wait:
                                   try again. The message says which
``RESULT_CODE_PERMISSION_DENIED``  You do not hold control, or the Core's authority file does not
                                   list your name as an operator. The message says which, and
                                   whether you can take control: ``authority/control``
``the Core went silent``           The Core or the link is down. The mission may still fly
``No module named 'poseidon'``     Make the Python module, in the folder of ``client.py``
=================================  ==============================================================

Next: :doc:`reference`.
