import math
import random

from vehicle import Setpoints, SurfaceVessel

LEG_SECONDS = 10
MAX_TURN = math.pi / 4


class Target(SurfaceVessel):
    def __init__(self, center, radius, start=None, speed=0.5, seed=1):
        super().__init__(battery_wh=math.inf)
        self.center = center
        self.start = start or center
        self.radius = radius
        self.speed = speed
        self.random = random.Random(seed)
        self.course = self.random.uniform(0, math.tau)
        self.left_of_leg = 0.0

    def update(self, state, step):
        if self.left_of_leg <= 0:
            self.left_of_leg += LEG_SECONDS
            self.turn(state)
        self.left_of_leg -= step
        self.command(Setpoints(yaw=self.course, speed=self.speed))
        return super().update(state, step)

    def turn(self, state):
        self.course += self.random.uniform(-MAX_TURN, MAX_TURN)
        way = self.speed * LEG_SECONDS
        end = (state.north + way * math.cos(self.course),
               state.east + way * math.sin(self.course))
        if math.dist(end, self.center) > self.radius:
            self.course = math.atan2(self.center[1] - state.east, self.center[0] - state.north)
