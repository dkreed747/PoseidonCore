A platform adapter
==================

An ``Io`` joins the Core to a device or a vehicle. It pushes telemetry in and carries commands out. In
``src/winch.cpp``, above the last line:

.. literalinclude:: ../../../plugins/example/src/winch.cpp
   :language: cpp
   :start-after: // docs: io
   :end-before: // docs: end io

It needs a device. This one is made up, so paste it above the ``Io``. Yours calls a driver:

.. literalinclude:: ../../../plugins/example/src/winch.cpp
   :language: cpp
   :start-after: // docs: device
   :end-before: // docs: end device

What it must promise
--------------------

===============================  ================================================================
When                             An ``Io``
===============================  ================================================================
It is made                       Pushes what it knows, does not wait for the device, and refuses a
                                 setting it cannot use. A throw stops the Core with your words
A setting has no effect          Refuses it, or says so once when it is made, such as a range without
                                 the position it needs. A sentence in your docs is not enough
Nobody commands a key            Makes the device safe. ``get`` gives null before the first write,
                                 once the last is older than the key's max age, once the behavior
                                 that gave it is interrupted, and once no tree flies. You decide
                                 what is safe, and write it down: behaviors only stop writing
A command makes no sense         Limits it, or takes it as no command
The device is silent             Pushes nothing. Never push the last value again: it would look new
The device is slow               Never waits in ``send``, which holds up the whole Core. Give the
                                 device a thread of its own. ``push`` may be called from any thread.
                                 To fly such an ``Io`` headless, see :doc:`fly`
The Core dies                    Cannot help. The device, or its controller, must stop by itself when
                                 it hears nothing
===============================  ================================================================

When nodes need each sample and not only the latest, see "Every sample" in :doc:`../forge/io`. Its
``heard`` is what a thread of the device would call, under a lock.

A struct on a key
-----------------

The winch's keys hold a number. For a struct ``T`` with its ``POSEIDON_STRUCT`` line:

======================  ====================================================================
In                      Write
======================  ====================================================================
The key's declaration   ``poseidon::type_of<T>()`` in place of ``poseidon::Type::Float``
A push                  ``ingest_->push("winch.state", T{...})``
``send``                ``poseidon::from_value<T>(*value)``, once ``value`` is not null
======================  ====================================================================

For the other robots of a team, wrap the declaration, on each robot that sends or reads the key:
``poseidon::shared(poseidon::telemetry("winch.line", ...), 60)``. The last number is how many seconds a
value is good for on the other robots. Take a time in which a few values come over your slowest link, and no
longer than an old value is of use: 60 does by radio and by sound. Give it the same number on each robot: the
one that sends stops at its own, and the one that reads goes by its own. How a mission reads it is in
:doc:`ports`.

A number takes 8 bytes on the way to another robot, and a sound modem's frame may have 32 for everything. Say how
many decimals the others need, a line for each such field, after the struct's own:

.. code-block:: cpp

   struct Line { double metres = 0; double tension = 0; };
   POSEIDON_STRUCT(Line, "winch.Line", metres, tension)
   POSEIDON_DECIMALS(Line, metres, 2)
   POSEIDON_DECIMALS(Line, tension, 0)

A length of 120.5 m then takes 3 bytes. On its own robot the number stays as it is. Give a field the same
decimals on each robot, or the key is not read, and the log says so. A key that is a plain number, as the
winch's are, cannot have decimals: put the number in a struct.

Test it
-------

A stand-in for the Core holds what the ``Io`` pushed and what a mission commands. In
``tests/winch_test.cpp``, above the last line:

.. literalinclude:: ../../../plugins/example/tests/winch_test.cpp
   :language: cpp
   :start-after: // docs: io
   :end-before: // docs: end io

For a vehicle
-------------

A winch has keys of its own. A vehicle declares the keys that the shipped behaviors steer by, such as
``nav.position`` and ``autopilot.speed``, from ``marine/platform.hpp`` or ``uuv/platform.hpp``, and then
they fly it unchanged. For the headers, ``CMakeLists.txt`` needs
``find_package(PoseidonMarine REQUIRED)`` and links ``Poseidon::marine`` in place of ``Poseidon::forge``.
For a vehicle that dives, that is ``PoseidonUuv`` and ``Poseidon::uuv``.

The behaviors also need ``platform.spec``, which says how slow, how fast, how tight and how
deep the vehicle goes. Push it once, in the constructor:

.. code-block:: cpp

   ingest.push("platform.spec", marine::PlatformSpec{.type = marine::VehicleType::Underwater,
                                                     .min_speed = 0.7,  // m/s. 0: turns on the spot
                                                     .max_speed = 2.5,
                                                     .yaw_rate = 0.08,  // radians/s, not degrees
                                                     .max_depth = 200});

The table of keys is in ``docs/platform.md`` in the repository, and
``plugins/sim`` is a whole one.

Reference: :doc:`../forge/io`.
