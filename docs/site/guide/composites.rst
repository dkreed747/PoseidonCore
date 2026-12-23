Order, choice and time
======================

Ten times a second, the Core asks the tree what to do. Each node answers that it is still **running**,
that it has **succeeded** or that it has **failed**. A node with children makes its answer from theirs.

=================================================  =================================================
You want                                           Use
=================================================  =================================================
One step after the other                           ``Sequence``
To stop when something is no longer true           A guard, or ``Sequence`` with ``memory: false``
Another way when the first one fails               ``Fallback``
Two things at once                                 ``Parallel``
To do one thing until another is so                ``Parallel`` with ``successes: 1, failures: 1``
To do two things while a check holds               ``Sequence`` with ``memory: false``: the check, then a
                                                   ``Parallel`` with ``successes: 1, failures: 1``
A time limit, a repeat, a turned answer            A decorator
=================================================  =================================================

``Sequence``
------------

It succeeds when all its children have, and fails with the first that fails.

.. literalinclude:: ../../../demo/guide/guard.yaml
   :language: yaml
   :caption: demo/guide/guard.yaml

- By default it goes on at the child that is running, and does not ask those before it again.
- With ``memory: false`` it begins at its first child in every tick, so a check in front of a drive holds
  all the way. When the check fails, the drive is stopped in the same tick.
- A step that is done would then be done again. **So give the steps a Sequence of their own**, as here.

A check that does not hold at the start goes further in, after the step that makes it hold:

.. literalinclude:: ../../../demo/guide/band.yaml
   :language: yaml
   :caption: demo/guide/band.yaml

``Fallback``
------------

It succeeds with the first child that does, and fails when all have failed.

.. literalinclude:: ../../../demo/guide/try.yaml
   :language: yaml
   :caption: demo/guide/try.yaml

It takes ``memory`` too. With ``false`` it tries the first child again in every tick, and goes back to it
as soon as that no longer fails.

``Parallel``
------------

It runs all its children at once, each until it has ended.

.. literalinclude:: ../../../demo/guide/survey.yaml
   :language: yaml
   :caption: demo/guide/survey.yaml

=====================================  =============================  ==============================
Ports                                  Succeeds                       Fails
=====================================  =============================  ==============================
None                                   When all have succeeded        With the first failure
``successes: 1``                       With the first success         When all have failed
``successes: 1, failures: 1``          With the first success         With the first failure
=====================================  =============================  ==============================

Take the last one beside a behavior that never ends.

By default a child that has ended counts, and is not run again. So a check beside a drive is asked only
until it has answered. With ``memory: false`` every child is run in every tick, and only what it answers in
that tick counts:

.. literalinclude:: ../../../demo/guide/watch.yaml
   :language: yaml
   :caption: demo/guide/watch.yaml

- **A check that holds is a success, so count it.** Here ``successes: 2`` is the check and the legs. With
  ``successes: 1`` the check alone is enough, and the mission succeeds in its first tick without a drive.
- When the check no longer holds, the mission fails and both behaviors are stopped in that tick. If a
  fallback tree follows, it takes over in the same tick, and only its commands reach the vehicle.
- It succeeds in a tick in which enough of its children do, here the check and the last leg.
- A step that is done begins again while the others run. So put only one child in it that ends by itself,
  and give the steps a ``Sequence`` of their own, as here.

The other way needs no such count: a ``Sequence`` with ``memory: false`` over the check and then a
``Parallel`` with ``successes: 1, failures: 1``. Take that one unless you want the check to count.

**One command, one node.** Two nodes cannot give the vehicle the same command at the same time. The
second one fails, with ``cannot command key``:

- Only one child of a ``Parallel`` may drive. A behavior that writes a command only now and then still
  has it while it runs.
- Steps after each other may. The next one takes the command over as soon as the one before it has ended,
  so two survey legs in a row fly, each with its own ``RunPayload``.
- With ``memory: false`` an earlier branch that begins to drive takes the command over from the one it
  interrupts. What the interrupted one commanded beside that, such as a depth or the payload, ends in the
  same tick. Only what a step of it wrote that had already ended stays for the key's max age.

Decorators
----------

A decorator has one child and changes what comes of it.

================  ===============  ===============================================================
Type              Ports            Use it to
================  ===============  ===============================================================
``Timeout``       ``seconds``      Fail a child that takes too long. ``Drift`` and ``Loiter`` nodes need one,
                                   or a ``Parallel``, to end
``ForceSuccess``                   Go on, however the child ended
``ForceFailure``                   Do something and still fail, so that a ``Fallback`` goes on to its
                                   next child
``Inverter``                       Turn a check round
``Repeat``        ``times``        Run a child that succeeds again
``Retry``         ``times``        Run a child that fails again, one tick later. Around a check, it waits
                                   until that holds
``OneShot``                        Run a child once in a mission, however often it is asked
``Guard``         ``condition``    Run the child only while a ``bool`` key is true
``GuardAbove``    ``value``,       Run the child only while a number is above ``limit``
                  ``limit``
``GuardBelow``    The same         Run the child only while it is below ``limit``
================  ===============  ===============================================================

If ``Retry`` or ``Repeat`` starts a child again that was cut off, such as by a ``Timeout``, nobody commands for
at least one tick in between. A drive hardly shows it, but a payload goes off and on again.

Guards
~~~~~~

A guard asks about one key in every tick. When the answer is no, its child is stopped in that tick and the
guard fails.

.. literalinclude:: ../../../demo/guide/home.yaml
   :language: yaml
   :caption: demo/guide/home.yaml

- ``GuardAbove`` is around the square only. When it fails, the ``Fallback`` goes on with the way home. **A low
  battery can be planned for, so it is part of the mission**, and not left to the fallback tree of
  :doc:`fallback`.
- **A mission that came home early has succeeded**, for its tree did. The Core prints ``mission succeeded``
  also when half of the square is missing.
- The ``Fallback`` turns for home when a leg fails too, whatever the reason.
- **Leave out** ``memory: false`` **on this** ``Fallback``. With it the square is tried again in every tick. A leg
  that ran out of time starts again a tick later, and so does the square when the battery swings back over its
  limit, so the vehicle may never come home. Without it, a vehicle on its way home stays on it.
- ``Guard`` is around the whole mission. **Around the square alone it would not be enough**: the way home
  would go on commanding a platform that no longer follows.
- At the limit itself a guard fails. It fails too when nobody reports the number, and the Core says which key.
- **A guard or a check?** A guard stops the one child that it is around. Take a check, such as
  ``PlatformReady`` or ``BatteryAboveReserve``, where there is no child to stop: under an ``Inverter`` or a
  ``Retry``.
- A guard knows no units. The battery is a share from 0 to 1, so its limit is 0.3 and not 30. A platform that
  reports it in percent would pass this guard until it is flat. ``BatteryAboveReserve`` refuses such a battery.
- Two things to ask are two guards, one in the other. ``GuardAbove`` over ``GuardBelow`` keeps a number
  between two limits.

To see it turn for home, fly it on the ocean with a small battery:

.. code-block:: sh

   MISSION=guide/home.yaml PLATFORM=fault.yaml \
     docker compose -f demo/compose.yaml run --rm demo

.. image:: home-track.png
   :width: 480
   :alt: The track: two sides of the square, the start of the third, and a straight line home

To see a takeover, copy ``demo/fault.yaml`` to ``demo/takeover.yaml`` and add ``stop_at: 90`` to its ``sim``
settings. The platform takes control after 90 s, on the way home, and the mission fails.

More examples
~~~~~~~~~~~~~

Twice there and back, with a stop on the first lap:

.. literalinclude:: ../../../demo/guide/patrol.yaml
   :language: yaml
   :caption: demo/guide/patrol.yaml

One thing until another is so:

.. literalinclude:: ../../../demo/guide/until.yaml
   :language: yaml
   :caption: demo/guide/until.yaml

``PlatformReady`` also says no once the platform has taken control, and that ends this mission too.

Next: :doc:`subtrees`.
