import http from 'k6/http';
import { check } from 'k6';
import { SharedArray } from 'k6/data';
import { Counter } from 'k6/metrics';
import exec from 'k6/execution';

const BASE_URL = __ENV.BASE_URL || 'http://127.0.0.1:8080';
const SCENARIO = __ENV.SCENARIO || 'spread'; // 'spread' (50 courses) | 'hot' (1 course SEN322)
const VUS = parseInt(__ENV.VUS || '200', 10);
const TOTAL_ITERS = parseInt(__ENV.ITERS || '50000', 10);

const tokens = new SharedArray('student_tokens', () =>
  open('./data/tokens.txt').trim().split('\n')
);
const courses = new SharedArray('courses', () =>
  JSON.parse(open('./data/courses.json'))
);

const regAccepted = new Counter('reg_accepted');
const regConflict = new Counter('reg_conflict');
const regErrors = new Counter('reg_errors');

http.setResponseCallback(http.expectedStatuses(201, 202, 409));

export const options = {
  scenarios: {
    registration_burst: {
      executor: 'shared-iterations',
      vus: VUS,
      iterations: TOTAL_ITERS,
      maxDuration: '5m',
    },
  },
  thresholds: {
    http_req_failed: ['rate<0.001'],
  },
};

export default function () {
  const idx = exec.scenario.iterationInTest;
  const token = tokens[idx % tokens.length];
  const courseId = SCENARIO === 'hot' ? courses[0] : courses[idx % courses.length];

  const res = http.post(
    `${BASE_URL}/api/v1/courses/${courseId}/register`,
    '{}',
    {
      headers: {
        'Content-Type': 'application/json',
        Authorization: `Bearer ${token}`,
      },
      tags: { name: 'POST /courses/:id/register' },
    }
  );

  if (res.status === 202 || res.status === 201) {
    regAccepted.add(1);
  } else if (res.status === 409) {
    regConflict.add(1);
  } else {
    regErrors.add(1);
  }

  check(res, {
    'valid status (201/202/409)': (r) => r.status === 201 || r.status === 202 || r.status === 409,
  });
}
